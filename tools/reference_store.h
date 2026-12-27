#pragma once
#include "kv_store.h"
#include "../src/attendance_workload.h"
#include <memory>
#ifdef KV_ROCKSDB
#include <rocksdb/cache.h>
#include <rocksdb/db.h>
#include <rocksdb/filter_policy.h>
#include <rocksdb/table.h>
#include <rocksdb/version.h>
#else
#include <leveldb/cache.h>
#include <leveldb/db.h>
#include <leveldb/write_batch.h>
#include <leveldb/filter_policy.h>
#endif

namespace paired {
using attendance::cache_bytes;
using attendance::flush_bytes;
using std::string;
#ifdef KV_ROCKSDB
namespace refdb=rocksdb;
constexpr const char* reference_name="rocksdb";
constexpr int major_version=ROCKSDB_MAJOR, minor_version=ROCKSDB_MINOR;
#else
namespace refdb=leveldb;
constexpr const char* reference_name="leveldb";
constexpr int major_version=refdb::kMajorVersion, minor_version=refdb::kMinorVersion;
#endif

inline void check(const refdb::Status& status) {
    if (!status.ok()) throw std::runtime_error(status.ToString());
}

class Reference {
#ifndef KV_ROCKSDB
    // The cache and filter must outlive the database.
    std::unique_ptr<refdb::Cache> cache{refdb::NewLRUCache(cache_bytes)};
    std::unique_ptr<const refdb::FilterPolicy> filter{refdb::NewBloomFilterPolicy(10)};
#endif
    std::unique_ptr<refdb::DB> db;
    refdb::ReadOptions read;
    refdb::WriteOptions write;
public:
    Reference(const string& path, bool create) {
        refdb::Options options;
        options.create_if_missing = create;
        options.error_if_exists = create;
        options.compression = refdb::kNoCompression;
        options.write_buffer_size = flush_bytes;
#ifdef KV_ROCKSDB
        refdb::BlockBasedTableOptions table;
        table.block_size=4096;
        table.block_cache=refdb::NewLRUCache(cache_bytes);
        table.filter_policy.reset(refdb::NewBloomFilterPolicy(10,false));
        options.table_factory.reset(refdb::NewBlockBasedTableFactory(table));
#else
        options.block_size = 4096;
        options.block_cache = cache.get();
        options.filter_policy = filter.get();
#endif
        read.verify_checksums = true;
        write.sync = true;
        refdb::DB* handle = nullptr;
        check(refdb::DB::Open(options, path, &handle));
        db.reset(handle);
    }
    void put(const string& id, const string& val) { check(db->Put(write,id,val)); }
#ifndef KV_ROCKSDB
    void put_batch(const std::vector<std::pair<string,string>>& rows) {
        leveldb::WriteBatch batch;
        for(const auto& r:rows) batch.Put(r.first,r.second);
        check(db->Write(write,&batch));
    }
#endif
    void erase(const string& id) { check(db->Delete(write,id)); }
    Value get(const string& id) {
        string val;
#ifdef KV_CLASSIC_LEVEL
        refdb::StringValueSink sink(&val);
        const auto status = db->Get(read,id,&sink);
#else
        const auto status = db->Get(read,id,&val);
#endif
        if (status.IsNotFound()) return std::nullopt;
        check(status);
        return val;
    }
    MemTable scan(const string& p) {
        MemTable rows;
        auto opts = read;
        opts.fill_cache = false;
        std::unique_ptr<refdb::Iterator> it(db->NewIterator(opts));
        it->Seek(p);
        while (it->Valid() && it->key().starts_with(p)) {
            rows.emplace(it->key().ToString(),it->value().ToString());
            it->Next();
        }
        check(it->status());
        return rows;
    }
    void compact() {
#ifdef KV_ROCKSDB
        refdb::FlushOptions opts;
        opts.wait=true;
        check(db->Flush(opts));
        check(db->CompactRange(refdb::CompactRangeOptions{},nullptr,nullptr));
#else
        db->CompactRange(nullptr,nullptr);
#endif
    }
};

struct Local : KVStore {
    Local(const string& path, bool) : KVStore(path,flush_bytes,cache_bytes) {}
};

} // namespace paired
