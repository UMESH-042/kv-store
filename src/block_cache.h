#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

// One immutable copy. A verification bit belongs to this allocation and
// record ordinal, never to the cache slot that can be reused after eviction.
struct KVLoadedBlock {
    const std::string data;
    explicit KVLoadedBlock(std::string bytes) : data(std::move(bytes)) {}
    size_t size() const { return data.size(); }

    template<class Verify>
    void verify_record(size_t ordinal,Verify verify) const {
        // 4096-byte blocks, minimum record length 16. A larger record
        // occupies a block by itself. Retain a checked fallback if this changes.
        if (ordinal>=256) { verify(); return; }
        auto& word=verified[ordinal/64];
        const uint64_t bit=uint64_t(1)<<(ordinal%64);
        if ((word.load(std::memory_order_relaxed)&bit)==0) {
            verify(); // An exception leaves the bit clear.
            word.fetch_or(bit,std::memory_order_relaxed);
        }
    }
private:
    // Relaxed is sufficient: cache locking publishes the immutable data.
    // A simultaneous first lookup can harmlessly repeat verification.
    mutable std::atomic<uint64_t> verified[4]={{0},{0},{0},{0}};
};

// A slot belongs to a block in a published, immutable table. Its address
// stays stable until clear() detaches it under exclusive engine access.
class BlockCache {
public:
    using Bytes=std::shared_ptr<const KVLoadedBlock>;
    struct Slot;
private:
    using List=std::list<std::pair<Slot*,Bytes>>;
    struct alignas(64) Shard {
        std::mutex mutex;
        List lru;
        size_t bytes=0;
        uint64_t evictions=0;
    };
public:
    struct Slot {
        std::optional<List::iterator> location;
    };

    explicit BlockCache(size_t budget) : budget_(budget), free_(budget) {
        while (count_<16 && budget/count_>=64*1024) count_*=2;
        shards_=std::make_unique<Shard[]>(count_);
    }

    Bytes get(Slot& slot,size_t stripe) {
        if (!budget_) return {};
        auto& s=shards_[stripe%count_];
        std::lock_guard guard(s.mutex);
        if (!slot.location) return {};
        s.lru.splice(s.lru.begin(),s.lru,*slot.location);
        return s.lru.front().second;
    }

    void insert(Slot& slot,size_t stripe,const Bytes& value) {
        if (!value || !value->size() || value->size()>budget_) return;
        auto& s=shards_[stripe%count_];
        const size_t n=value->size();
        // A full cache often replaces a block with another of the same
        // size. Reuse its node without changing global counts or capacity.
        if (n>free_.load(std::memory_order_relaxed)) {
            std::lock_guard guard(s.mutex);
            if (slot.location) return;
            const size_t share=budget_/count_;
            if ((n>=share || s.bytes>=share-n) && !s.lru.empty() &&
                s.lru.back().second->size()==n) {
                auto last=std::prev(s.lru.end());
                last->first->location.reset();
                last->first=&slot;
                last->second=value;
                slot.location=last;
                s.lru.splice(s.lru.begin(),s.lru,last);
                ++s.evictions;
                return;
            }
        }

        // Only changes in occupancy take this lock. Take it before any
        // shard lock, and hold at most one shard lock at a time.
        std::lock_guard fill(fills_);
        std::unique_lock target(s.mutex);
        if (slot.location) return;
        size_t available=free_.load(std::memory_order_relaxed);
        while (n>available || entries_>=max_entries) {
            // Reclaim from a busier shard if the target is below its share.
            Shard* victim=&s;
            if (!s.bytes || s.bytes<(budget_-available)/count_)
                for (size_t i=0;i<count_;++i)
                    if (shards_[i].bytes>victim->bytes) victim=&shards_[i];
            if (victim==&s) {
                available+=evict(s);
            } else {
                target.unlock();
                {
                    std::lock_guard guard(victim->mutex);
                    available+=evict(*victim);
                }
                target.lock();
                if (slot.location) return;
            }
        }
        s.lru.emplace_front(&slot,value);
        slot.location=s.lru.begin();
        s.bytes+=n;
        free_.store(available-n,std::memory_order_relaxed);
        ++entries_;
    }

    // These three calls have exclusive engine access.
    void clear() {
        for (size_t i=0;i<count_;++i) {
            auto& s=shards_[i];
            for (auto& entry:s.lru) entry.first->location.reset();
            s.lru.clear();
            s.bytes=0;
        }
        free_.store(budget_,std::memory_order_relaxed);
        entries_=0;
    }
    size_t bytes() const { return budget_-free_.load(std::memory_order_relaxed); }
    uint64_t evictions() const {
        uint64_t total=0;
        for (size_t i=0;i<count_;++i) total+=shards_[i].evictions;
        return total;
    }

private:
    size_t evict(Shard& s) {
        auto& last=s.lru.back();
        auto n=last.second->size();
        last.first->location.reset();
        s.bytes-=n;
        s.lru.pop_back();
        ++s.evictions;
        --entries_;
        free_.fetch_add(n,std::memory_order_relaxed);
        return n;
    }

    static constexpr size_t max_entries=4096;
    std::mutex fills_;
    const size_t budget_;
    std::atomic<size_t> free_;
    size_t entries_=0,count_=1;
    std::unique_ptr<Shard[]> shards_;
};
