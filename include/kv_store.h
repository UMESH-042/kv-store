#pragma once
#include "memtable.h"
#include <mutex>
#include <array>
#include <atomic>
#include <deque>
#include <utility>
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
    // Successful WAL appends only. Excludes recovery and log resets.
    uint64_t operations=0, write_requests=0, wal_syncs=0, max_group_requests=0;
};

// Owns its keys and values. Keep the batch immutable while write() is running.
class WriteBatch {
    friend class KVStore;
    using Operation = std::pair<std::string, Value>;
    std::vector<Operation> ops;
public:
    WriteBatch& put(std::string key, std::string value) {
        ops.emplace_back(std::move(key), std::move(value));
        return *this;
    }
    WriteBatch& erase(std::string key) {
        ops.emplace_back(std::move(key), std::nullopt);
        return *this;
    }
    void clear() { ops.clear(); }
    size_t size() const { return ops.size(); }
};

class BlockCache;
struct KVLoadedBlock;
class KVStore {
public:
    explicit KVStore(std::string directory, size_t flush_bytes = 1024 * 1024,
                     size_t cache_bytes = 1024 * 1024);
    ~KVStore();
    void put(const std::string& key, const std::string& value);
    void erase(const std::string& key);
    // Atomic visibility and process-crash recovery for an ordered set of changes.
    void write(const WriteBatch& batch);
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
    // Serialize WAL appends, resets and publication. If both are needed,
    // take mutation before the reader stripes. Readers never take mutation.
    std::mutex mutation;
    std::atomic<bool> failed{false}; // A sync can fail while reads are in flight.
    MemTable pending;
    struct Table;
    std::unique_ptr<BlockCache> cache;
    struct ReadSlot;
    static constexpr size_t slot_count=16;
    std::unique_ptr<ReadSlot[]> counters;
    ReadSlot& reader_slot();
    WriteStats writes;
    std::vector<std::unique_ptr<Table>> tables; // oldest to newest
    std::mutex admission;
    std::atomic<bool> draining{false};
    std::unique_lock<std::mutex> read_lock(ReadSlot&);
    using Exclusive=std::array<std::unique_lock<std::mutex>,slot_count>;
    Exclusive exclusive_lock();
    void check();
    void release();
    struct Writer;
    std::mutex queue_mutex;
    std::deque<Writer*> writers;
    void submit(const WriteBatch::Operation* ops, size_t count);
    void commit_group(Writer* const* group, size_t count);
    MemTable merged(const std::string&);
    void flush_pending();
    std::unique_ptr<Table> open_table(uint32_t id);
    std::shared_ptr<const KVLoadedBlock> load_block(const Table&, size_t block, ReadSlot* point);
    uint64_t stream_merge(int fd,size_t first);
    void publish(size_t first);
};
