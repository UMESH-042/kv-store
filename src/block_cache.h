#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include <utility>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

// The store's shared lock pins generations. Each shard owns its LRU and
// index. No shard lock is held across disk I/O, checksum checks or decoding.
class BlockCache {
public:
    struct Key {
        uint32_t generation;
        int64_t offset;
        bool operator==(const Key& other) const {
            return generation==other.generation && offset==other.offset;
        }
    };
    using Bytes=std::shared_ptr<const std::string>;

    explicit BlockCache(size_t budget) {
        // Keep a single exact LRU for small caches. Divide both budgets,
        // including the remainder, without multiplying them by shard count.
        while (count_<32 && budget/count_>=64*1024) count_*=2;
        shards_=std::make_unique<Shard[]>(count_);
        for (size_t i=0;i<count_;++i)
            shards_[i].budget=budget/count_+(i<budget%count_);
    }

    Bytes get(Key key) {
        auto& s=shard(key);
        if (!s.budget) return {};
        std::lock_guard guard(s.mutex);
        auto it=s.index.find(key);
        if (it==s.index.end()) return {};
        s.lru.splice(s.lru.begin(),s.lru,it->second);
        return it->second->second;
    }

    void insert(Key key, Bytes value) {
        auto& s=shard(key);
        if (!value || value->size()>s.budget || !s.budget) return;
        std::lock_guard guard(s.mutex);
        // Two readers can miss the same immutable block at the same time.
        if (auto it=s.index.find(key);it!=s.index.end()) {
            s.lru.splice(s.lru.begin(),s.lru,it->second);
            return;
        }
        while (!s.lru.empty() &&
               (value->size()>s.budget-s.bytes || s.lru.size()>=max_entries/count_)) {
            auto& last=s.lru.back();
            s.bytes-=last.second->size();
            s.index.erase(last.first);
            s.lru.pop_back();
            ++s.evictions;
        }
        s.lru.emplace_front(key,std::move(value));
        try { s.index.emplace(key,s.lru.begin()); }
        catch (...) { s.lru.pop_front(); throw; }
        s.bytes+=s.lru.front().second->size();
    }

    // These three operations run with the store locked exclusively.
    void clear() {
        for (size_t i=0;i<count_;++i) {
            auto& s=shards_[i];
            s.index.clear();
            s.lru.clear();
            s.bytes=0;
        }
    }
    size_t bytes() const {
        size_t total=0;
        for (size_t i=0;i<count_;++i) total+=shards_[i].bytes;
        return total;
    }
    uint64_t evictions() const {
        uint64_t total=0;
        for (size_t i=0;i<count_;++i) total+=shards_[i].evictions;
        return total;
    }

private:
    static constexpr size_t max_entries=4096;
    struct Hash {
        size_t operator()(const Key& k) const {
            auto x=static_cast<uint64_t>(k.offset)^(uint64_t(k.generation)<<32);
            x=(x^(x>>30))*0xbf58476d1ce4e5b9ULL;
            return static_cast<size_t>(x^(x>>27));
        }
    };
    using List=std::list<std::pair<Key,Bytes>>;
    struct alignas(64) Shard {
        std::mutex mutex;
        List lru;
        std::unordered_map<Key,List::iterator,Hash> index;
        size_t budget=0,bytes=0;
        uint64_t evictions=0;
    };
    size_t count_=1;
    std::unique_ptr<Shard[]> shards_;
    Shard& shard(const Key& key) { return shards_[(Hash{}(key)>>16)&(count_-1)]; }
};
