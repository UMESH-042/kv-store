// Optional embedded-engine comparison. No external database is linked into the regular CLI.
#include "kv_store.h"
#include "../src/attendance_workload.h"
#ifdef KV_ROCKSDB
#include <rocksdb/cache.h>
#include <rocksdb/db.h>
#include <rocksdb/filter_policy.h>
#include <rocksdb/table.h>
#include <rocksdb/version.h>
#else
#include <leveldb/cache.h>
#include <leveldb/db.h>
#include <leveldb/filter_policy.h>
#endif
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>

namespace {
using namespace attendance;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
double micros(Clock::time_point start) {
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

#ifdef KV_ROCKSDB
namespace refdb=rocksdb;
constexpr const char* reference_name="rocksdb";
constexpr int major_version=ROCKSDB_MAJOR, minor_version=ROCKSDB_MINOR;
#else
namespace refdb=leveldb;
constexpr const char* reference_name="leveldb";
constexpr int major_version=refdb::kMajorVersion, minor_version=refdb::kMinorVersion;
#endif

void check(const refdb::Status& status) {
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

template<class Store>
void populate(const fs::path& dir, int people, int sessions) {
    Store db(dir.string(),true);
    for (int s=1;s<=sessions;++s) {
        for (int t=1;t<=people;++t) db.put(key(s,t),summary(s,t));
        if (s%std::max(1,sessions/10)==0) std::cout << "seeded_sessions=" << s << std::endl;
    }
    db.compact();
}

template<class Store>
std::unique_ptr<Store> open_store(const fs::path& dir, const string& name, const char* phase) {
    auto start=Clock::now();
    auto db=std::make_unique<Store>(dir.string(),false);
    std::cout << "engine=" << name << " " << phase << "_ms=" << micros(start)/1000 << std::endl;
    return db;
}

double median(std::vector<double> v) {
    std::sort(v.begin(),v.end());
    return (v[(v.size()-1)/2]+v[v.size()/2])/2;
}
struct Results {
    string phase;
    std::vector<double> rates, p50s, p99s;
    explicit Results(string label): phase(std::move(label)) {}
    void add(const string& name, int trial, std::vector<double>& samples, double wall_us) {
        std::sort(samples.begin(),samples.end());
        const auto n=samples.size();
        rates.push_back(1e6*static_cast<double>(n)/wall_us);
        p50s.push_back(samples[(n-1)/2]);
        p99s.push_back(samples[(n*99-1)/100]);
        std::cout << "engine=" << name << " phase=" << phase << " trial=" << trial
                  << " ops=" << n << " wall_ms=" << wall_us/1000
                  << " ops_s=" << rates.back() << " p50_us=" << p50s.back()
                  << " p99_us=" << p99s.back() << std::endl;
    }
    void report(const string& name) const {
        std::cout << "median engine=" << name << " phase=" << phase
                  << " ops_s=" << median(rates) << " p50_us=" << median(p50s)
                  << " p99_us=" << median(p99s) << std::endl;
    }
};

template<class Store>
struct Runner {
    string name;
    fs::path dir;
    std::unique_ptr<Store> db;
    Results global{"history"}, recent{"recent"}, missing{"missing"}, writes{"checkin"};
    Runner(string label, const fs::path& root)
        : name(std::move(label)),dir(root/name),db(open_store<Store>(dir,name,"open")) {}

    void rosters(int people, int sessions, bool timed) {
        std::vector<double> samples;
        for (int s=1;s<=sessions;++s) {
            const auto p=prefix(s);
            auto start=Clock::now();
            auto rows=db->scan(p);
            samples.push_back(micros(start));
            require(rows.size()==static_cast<size_t>(people),"Roster size mismatch");
            int t=0;
            for (const auto& row:rows) {
                ++t;
                if (row.first!=key(s,t) || row.second!=summary(s,t))
                    throw std::runtime_error("Incorrect roster for "+row.first);
            }
        }
        if (timed) {
            Results scans("roster");
            scans.add(name,1,samples,std::accumulate(samples.begin(),samples.end(),0.0));
        }
        std::cout << "engine=" << name << " verified_history=" << int64_t(people)*sessions << std::endl;
    }

    void read(const std::vector<Query>& trace, Results& out, int trial) {
        std::vector<double> samples;
        samples.reserve(trace.size());
        const auto begin=Clock::now();
        for (const auto& q:trace) {
            auto start=Clock::now();
            auto val=db->get(q.id);
            samples.push_back(micros(start));
            if (val!=q.answer) throw std::runtime_error("Lookup mismatch for "+q.id);
        }
        out.add(name,trial,samples,micros(begin));
    }

    void arrivals(int session,int count,int trial) {
        std::vector<double> samples;
        samples.reserve(count);
        const string first="present@09:00";
        const auto begin=Clock::now();
        for (int t=1;t<=count;++t) {
            const auto id=key(session,t);
            auto start=Clock::now();
            if (!checkin(*db,id,first)) throw std::runtime_error("Unexpected duplicate");
            samples.push_back(micros(start));
        }
        writes.add(name,trial,samples,micros(begin));
        for (int t=1;t<=count;++t)
            require(!checkin(*db,key(session,t),"present@09:15"),"Retry accepted");
    }

    void restart(int people,int sessions,int arrivals,int rounds) {
        db.reset();
        db=open_store<Store>(dir,name,"reopen");
        for (int s=sessions+1;s<=sessions+rounds;++s) {
            auto rows=db->scan(prefix(s));
            require(rows.size()==static_cast<size_t>(arrivals),"Wrong count after reopen");
            for (int t=1;t<=arrivals;++t)
                require(rows.at(key(s,t))=="present@09:00","Wrong first timestamp");
        }
        rosters(people,sessions,false);
        std::cout << "engine=" << name << " verified_arrivals=" << arrivals*rounds
                  << " rejected_retries=" << arrivals*rounds << std::endl;
        for (const auto* result:{&global,&recent,&missing,&writes}) result->report(name);
    }
};
} // namespace

int main(int argc,char** argv) try {
    const bool reuse=argc==7 && string(argv[5])=="--copy-seed";
    require(argc==5 || argc==6 || reuse,
            "Usage: compare NEW_DIR TRAINEES SESSIONS READS [NEW_STAGING_DIR | --copy-seed CLOSED_SEED_DIR]");
    const int rounds=4;
    const int people=number(argv[2],999998), sessions=number(argv[3],999999-rounds);
    const int reads=number(argv[4],1000000), arrivals=std::min(people,1000);
    require(int64_t(people)*sessions<=10000000,"Limit history to 10 million records");
    const fs::path root=argv[1], source=argc>5 ? fs::path(argv[argc-1]) : root;
    if (reuse) {
        require(fs::is_regular_file(source/"kv"/"MANIFEST") &&
                fs::is_regular_file(source/reference_name/"CURRENT") &&
                fs::file_size(source/"kv"/"wal.log")==0,"Expected closed, compacted seed databases");
    }
    require(fs::create_directory(root),"Choose a fresh output directory");
    if (argc==6) require(fs::create_directory(source),"Choose a fresh staging directory");
    std::cout << std::fixed << std::setprecision(2)
              << reference_name << "=" << major_version << "." << minor_version
              << " people=" << people << " sessions=" << sessions << " reads=" << reads
              << " rounds=" << rounds << " seed_mode=" << (reuse?"copy":(argc==6?"staged":"direct"))
              << " cache_bytes=" << cache_bytes << " buffer_bytes=" << flush_bytes
              << " sync=1 checksums=1 compression=0" << std::endl;
    if (!reuse) {
        std::cout << "seeding=kv" << std::endl;
        populate<Local>(source/"kv",people,sessions);
        std::cout << "seeding=" << reference_name << std::endl;
        populate<Reference>(source/reference_name,people,sessions);
    }
    // Only copy closed, flat database directories. Open the fresh copies for all tests.
    if (argc>5) {
        for (auto name:{"kv",reference_name}) {
            require(fs::create_directory(root/name),"Destination already exists");
            for (const auto& entry:fs::directory_iterator(source/name)) {
                require(!entry.is_symlink() && entry.is_regular_file(),"Unexpected seed entry");
                fs::copy_file(entry.path(),root/name/entry.path().filename());
            }
        }
    }
    Runner<Local> kv("kv",root);
    Runner<Reference> other(reference_name,root);
    kv.rosters(people,sessions,true);
    other.rosters(people,sessions,true);
    // Both engines consume each exact in-memory trace, with balanced execution order.
    for (int i=0;i<rounds;++i) {
        auto history=trace(people,sessions,reads,false,42+i);
        auto recent=trace(people,sessions,reads,true,42+i);
        auto paired=[&](auto run) {
            if (i%2==0) { run(kv); run(other); }
            else { run(other); run(kv); }
        };
        paired([&](auto& r){r.read(history,r.global,i+1);});
        paired([&](auto& r){r.read(recent,r.recent,i+1);});
        for (auto& q:history) { q.id+="x"; q.answer.reset(); }
        paired([&](auto& r){r.read(history,r.missing,i+1);});
    }
    for (int i=0;i<rounds;++i) {
        auto run=[&](auto& r){r.arrivals(sessions+i+1,arrivals,i+1);};
        if (i%2==0) { run(kv); run(other); }
        else { run(other); run(kv); }
    }
    const auto stats=kv.db->stats();
    std::cout << "kv lookup_index_bytes=" << stats.lookup_index_bytes
              << " mapped_bytes=" << stats.mapped_bytes
              << " point_decodes=" << stats.point_decodes
              << " bloom_bytes=" << stats.bloom_bytes << std::endl;
    kv.restart(people,sessions,arrivals,rounds);
    other.restart(people,sessions,arrivals,rounds);
    std::cout << "Comparison checks passed" << std::endl;
    return 0;
} catch (const std::exception& e) {
    std::cerr << "compare: " << e.what() << '\n';
    return 1;
}
