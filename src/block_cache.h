#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include <utility>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>

// The store mutex protects all cache operations. The budget counts block
// payload bytes, plus a separate entry cap to bound container overhead.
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

    explicit BlockCache(size_t budget) : budget_(budget) {}

    Bytes get(Key key) {
        auto it=index_.find(key);
        if (it==index_.end()) return {};
        lru_.splice(lru_.begin(),lru_,it->second);
        return it->second->second;
    }

    void insert(Key key, Bytes value) {
        if (!value || !budget_ || value->size()>budget_) return;
        if (auto it=index_.find(key);it!=index_.end()) {
            bytes_-=it->second->second->size();
            lru_.erase(it->second);
            index_.erase(it);
        }
        while (!lru_.empty() &&
               (value->size()>budget_-bytes_ || lru_.size()>=max_entries)) {
            auto& last=lru_.back();
            bytes_-=last.second->size();
            index_.erase(last.first);
            lru_.pop_back();
            ++evictions_;
        }
        lru_.emplace_front(key,std::move(value));
        try { index_.emplace(key,lru_.begin()); }
        catch (...) { lru_.pop_front(); throw; }
        bytes_+=lru_.front().second->size();
    }

    void clear() {
        index_.clear();
        lru_.clear();
        bytes_=0;
    }

    size_t bytes() const { return bytes_; }
    uint64_t evictions() const { return evictions_; }

private:
    static constexpr size_t max_entries=4096;
    struct Hash {
        size_t operator()(const Key& k) const {
            auto a=std::hash<uint32_t>{}(k.generation);
            auto b=std::hash<int64_t>{}(k.offset);
            return a^(b+0x9e3779b9u+(a<<6)+(a>>2));
        }
    };
    using List=std::list<std::pair<Key,Bytes>>;
    List lru_;
    std::unordered_map<Key,List::iterator,Hash> index_;
    size_t budget_,bytes_=0;
    uint64_t evictions_=0;
};
