#pragma once
#include "memtable.h"
#include <mutex>
#include <memory>
#include <vector>
#include <cstdint>

struct ReadStats {
    size_t runs=0, records=0, index_entries=0, bloom_bytes=0, cache_bytes=0;
    uint64_t bloom_checks=0, bloom_negatives=0, block_reads=0;
    uint64_t cache_hits=0, cache_misses=0, cache_evictions=0;
};

class BlockCache;
class KVStore {
public:
    explicit KVStore(std::string directory, size_t flush_bytes = 1024 * 1024,
                     size_t cache_bytes = 1024 * 1024);
    ~KVStore();
    void put(const std::string& key, const std::string& value);
    void erase(const std::string& key);
    Value get(const std::string& key);
    void flush();
    void compact();
    ReadStats stats();
    MemTable scan(const std::string& prefix = "");

private:
    std::string dir;
    size_t limit;
    int lock_fd = -1, log_fd = -1;
    bool failed = false;
    MemTable pending;
    struct Table;
    std::unique_ptr<BlockCache> cache;
    ReadStats reads;
    std::vector<std::unique_ptr<Table>> tables; // oldest to newest
    std::mutex mutex;
    void check();
    void release();
    void update(const std::string&, const Value&);
    MemTable merged(const std::string&);
    void flush_pending();
    std::unique_ptr<Table> open_table(uint32_t id);
    std::shared_ptr<const std::string> load_block(const Table&, size_t block, bool point_lookup);
    void publish(const MemTable& rows, bool replace_all);
};
