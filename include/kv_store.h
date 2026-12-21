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
    size_t lookup_index_bytes=0; // Tag/offset capacity and added per-block metadata.
    uint64_t point_decodes=0; // Full record comparisons on point reads.
    uint64_t mapped_bytes=0; // Virtual mapping length, not resident RAM.
};

struct WriteStats {
    uint64_t wal_bytes=0, payload_bytes=0, sstable_bytes=0, manifest_bytes=0;
    uint64_t flushes=0, compactions=0, merged_runs=0;
    uint64_t active_sstable_bytes=0;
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
    WriteStats write_stats();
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
    WriteStats writes;
    std::vector<std::unique_ptr<Table>> tables; // oldest to newest
    std::mutex mutex;
    void check();
    void release();
    void update(const std::string&, const Value&);
    MemTable merged(const std::string&);
    void flush_pending();
    std::unique_ptr<Table> open_table(uint32_t id);
    std::shared_ptr<const std::string> load_block(const Table&, size_t block, bool point_lookup);
    uint64_t stream_merge(int fd,size_t first);
    void publish(size_t first);
};
