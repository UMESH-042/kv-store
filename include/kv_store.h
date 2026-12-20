#pragma once
#include "memtable.h"
#include <mutex>
#include <cstdint>

class KVStore {
public:
    explicit KVStore(std::string directory, size_t flush_bytes = 1024 * 1024);
    ~KVStore();
    void put(const std::string& key, const std::string& value);
    void erase(const std::string& key);
    Value get(const std::string& key);
    void compact();
    MemTable scan(const std::string& prefix = "");

private:
    std::string dir;
    size_t limit;
    int lock_fd = -1, log_fd = -1, table_fd = -1;
    bool failed = false;
    MemTable pending;
    std::map<std::string, int64_t> index;
    std::mutex mutex;
    void check();
    void release();
    void update(const std::string&, const Value&);
    MemTable merged(const std::string&);
    void flush();
};
