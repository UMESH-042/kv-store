#include "kv_store.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>

using Clock=std::chrono::steady_clock;
using std::string;

namespace {
size_t number(const char* text,size_t maximum) {
    size_t used=0;
    if (!text[0] || text[0]=='-') throw std::invalid_argument("positive integer expected");
    auto value=std::stoull(text,&used);
    if (used!=string(text).size() || !value || value>maximum)
        throw std::invalid_argument("benchmark argument outside supported range");
    return static_cast<size_t>(value);
}

string key_for(size_t i,bool present=true) {
    auto digits=std::to_string(i*2+(present ? 0 : 1));
    return "key/"+string(10-digits.size(),'0')+digits;
}

double microseconds(Clock::time_point start,Clock::time_point end) {
    return std::chrono::duration<double,std::micro>(end-start).count();
}

struct Timings {
    std::vector<double> latencies;
    explicit Timings(size_t n) { latencies.reserve(n); }

    template<class F>
    void measure(F operation) {
        auto start=Clock::now();
        operation();
        latencies.push_back(microseconds(start,Clock::now()));
    }

    void report(const char* phase,double wall_us) {
        std::sort(latencies.begin(),latencies.end());
        auto percentile=[&](size_t pct) {
            size_t rank=(latencies.size()*pct+99)/100;
            return latencies[rank-1];
        };
        std::cout << "phase=" << phase
                  << " ops=" << latencies.size()
                  << " wall_ms=" << wall_us/1000
                  << " ops_per_sec=" << (wall_us>0 ? double(latencies.size())*1000000.0/wall_us : 0)
                  << " p50_us=" << percentile(50)
                  << " p95_us=" << percentile(95)
                  << " p99_us=" << percentile(99) << '\n';
    }
};

void report_writes(const WriteStats& before,const WriteStats& after) {
    auto payload=after.payload_bytes-before.payload_bytes;
    auto wal=after.wal_bytes-before.wal_bytes;
    auto sst=after.sstable_bytes-before.sstable_bytes;
    auto manifest=after.manifest_bytes-before.manifest_bytes;
    std::cout << "  payload_bytes=" << payload
              << " wal_bytes=" << wal
              << " sstable_bytes=" << sst
              << " manifest_bytes=" << manifest
              << " flushes=" << after.flushes-before.flushes
              << " compactions=" << after.compactions-before.compactions
              << " merged_runs=" << after.merged_runs-before.merged_runs
              << " active_sstable_bytes=" << after.active_sstable_bytes;
    if (payload) std::cout << " engine_write_amplification="
                           << (double(wal)+double(sst)+double(manifest))/double(payload);
    std::cout << '\n';
}

struct Query { string key; size_t index; bool present; };

void bench_reads(const string& dir,const std::vector<Query>& trace,
                 const std::vector<bool>& updated,const string& original,
                 const string& replacement,size_t budget,const char* label) {
    // Exclude startup and index reconstruction from the timed read phase.
    KVStore db(dir,64*1024,budget);
    Timings timings(trace.size());
    auto start=Clock::now();
    for (const auto& q:trace) {
        Value value;
        timings.measure([&]{ value=db.get(q.key); });
        if (q.present ? (!value || *value!=(updated[q.index] ? replacement : original)) : bool(value))
            throw std::runtime_error("benchmark read verification failed");
    }
    auto end=Clock::now();
    timings.report(label,microseconds(start,end));
    auto s=db.stats();
    std::cout << "  runs=" << s.runs << " records=" << s.records
              << " index_entries=" << s.index_entries
              << " bloom_negatives=" << s.bloom_negatives
              << " block_reads=" << s.block_reads
              << " cache_hits=" << s.cache_hits
              << " cache_misses=" << s.cache_misses
              << " cache_evictions=" << s.cache_evictions
              << " cache_bytes=" << s.cache_bytes << '\n';
}

void compact(KVStore& db,const char* name) {
    auto before=db.write_stats();
    auto start=Clock::now();
    db.compact();
    auto end=Clock::now();
    std::cout << "phase=" << name << " wall_ms=" << microseconds(start,end)/1000 << '\n';
    report_writes(before,db.write_stats());
}
}

int main(int argc,char** argv) try {
    if (argc<2 || argc>5)
        throw std::invalid_argument("bench NEW_DIRECTORY [records=2000] [reads=10000] [value_bytes=128]");
    size_t records=argc>2 ? number(argv[2],100000) : 2000;
    size_t reads=argc>3 ? number(argv[3],1000000) : 10000;
    size_t value_bytes=argc>4 ? number(argv[4],65536) : 128;
    if (uint64_t(records)*value_bytes>256ull*1024*1024)
        throw std::invalid_argument("benchmark dataset exceeds 256 MiB payload");
    string dir=argv[1];
    // Never open, clear, or overwrite an existing database for a benchmark.
    if (!std::filesystem::create_directory(dir))
        throw std::runtime_error("benchmark directory already exists; choose a new path");
    string original(value_bytes,'x'), replacement(value_bytes,'u');
    std::vector<bool> updated(records,false);
    std::mt19937_64 rng(42);
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "records=" << records << " read_ops=" << reads
              << " value_bytes=" << value_bytes
              << " flush_threshold=65536 seed=42\n";
    {
        KVStore db(dir,64*1024);
        Timings inserts(records);
        auto before=db.write_stats();
        auto start=Clock::now();
        for (size_t i=0;i<records;++i) {
            auto key=key_for(i);
            inserts.measure([&]{ db.put(key,original); });
        }
        db.flush();
        auto end=Clock::now();
        inserts.report("insert",microseconds(start,end));
        report_writes(before,db.write_stats());
        compact(db,"base_compaction");

        size_t updates=std::max<size_t>(1,records/4);
        Timings changes(updates);
        before=db.write_stats();
        start=Clock::now();
        for (size_t i=0;i<updates;++i) {
            size_t index=static_cast<size_t>(rng()%records);
            auto key=key_for(index);
            changes.measure([&]{ db.put(key,replacement); });
            updated[index]=true;
            if ((i+1)%32==0) db.flush();
        }
        db.flush();
        end=Clock::now();
        changes.report("update",microseconds(start,end));
        report_writes(before,db.write_stats());
    }

    std::vector<Query> trace;
    trace.reserve(reads);
    for (size_t i=0;i<reads;++i) {
        bool present=i%4!=3;
        size_t range=present ? std::min<size_t>(64,records) : records;
        size_t index=static_cast<size_t>(rng()%range);
        trace.push_back({key_for(index,present),index,present});
    }
    bench_reads(dir,trace,updated,original,replacement,0,"read_no_cache");
    bench_reads(dir,trace,updated,original,replacement,1024*1024,"read_lru");
    {
        KVStore db(dir);
        compact(db,"final_compaction");
        for (size_t i=0;i<records;++i)
            if (db.get(key_for(i))!=(updated[i] ? replacement : original))
                throw std::runtime_error("benchmark final verification failed");
    }
    std::cout << "Benchmark verification passed; database kept at " << dir << '\n';
} catch (const std::exception& e) {
    std::cerr << "Benchmark error: " << e.what() << '\n';
    return 1;
}
