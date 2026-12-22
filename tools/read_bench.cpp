// Same driver for the pre-change and working engines. See compare_reads.py.
#include "kv_store.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

using namespace std;
using Clock=chrono::steady_clock;
constexpr size_t rows=2048, value_bytes=128, budget=1024*1024;

int main(int argc,char** argv) try {
    if (argc!=4) throw runtime_error("usage: read-bench NEW_DIR READS THREADS");
    string dir=argv[1];
    size_t count=stoull(argv[2]), workers=stoull(argv[3]);
    if (!workers || workers>8 || count<workers || count>4000000 || count%workers)
        throw runtime_error("invalid read or thread count");
    if (!filesystem::create_directory(dir)) throw runtime_error("use a fresh directory");

    vector<string> keys,values;
    {
        KVStore seed(dir);
        WriteBatch batch;
        for (size_t i=0;i<rows;++i) {
            keys.push_back("customer/"+to_string(100000+i));
            values.push_back(to_string(i));
            values.back().resize(value_bytes,static_cast<char>('a'+i%26));
            batch.put(keys.back(),values.back());
        }
        seed.write(batch);
        seed.flush();
    }
    KVStore db(dir,1024*1024,budget);
    for (size_t i=0;i<rows;++i)
        if (db.get(keys[i])!=values[i]) throw runtime_error("warmup mismatch");
    auto start_stats=db.stats();
    if (start_stats.runs!=1 || start_stats.records!=rows) throw runtime_error("unexpected run");

    mt19937 random_keys(42);
    vector<size_t> trace(count);
    for (auto& i:trace) i=random_keys()%rows;
    vector<int64_t> ns(count);
    vector<exception_ptr> errors(workers);
    vector<Clock::time_point> finished(workers);
    vector<thread> threads;
    atomic<size_t> ready{0};
    atomic<bool> go{false};
    const size_t chunk=count/workers;
    try {
        for (size_t t=0;t<workers;++t) threads.emplace_back([&,t] {
            ++ready;
            while (!go.load()) this_thread::yield();
            try {
                for (size_t i=t*chunk;i<(t+1)*chunk;++i) {
                    auto id=trace[i];
                    const auto begin=Clock::now();
                    auto got=db.get(keys[id]);
                    ns[i]=chrono::duration_cast<chrono::nanoseconds>(Clock::now()-begin).count();
                    if (got!=values[id]) throw runtime_error("read mismatch");
                }
                finished[t]=Clock::now();
            } catch (...) { errors[t]=current_exception(); }
        });
    } catch (...) {
        go=true;
        for (auto& t:threads) t.join();
        throw;
    }
    while (ready.load()!=workers) this_thread::yield();
    const auto start=Clock::now();
    go=true;
    for (auto& t:threads) t.join();
    for (const auto& error:errors) if (error) rethrow_exception(error);
    double seconds=chrono::duration<double>(*max_element(finished.begin(),finished.end())-start).count();
    auto stats=db.stats();
    auto hits=stats.cache_hits-start_stats.cache_hits;
    auto misses=stats.cache_misses-start_stats.cache_misses;
    if (hits+misses!=count || stats.cache_bytes>budget || seconds<=0)
        throw runtime_error("invalid counters or duration");
    sort(ns.begin(),ns.end());
    auto pct=[&](size_t p) { return ns[(p*count+99)/100-1]/1000.0; };
    cout<<rows<<','<<value_bytes<<','<<budget<<','<<count<<','<<workers<<','
        <<hits<<','<<misses<<','<<fixed<<setprecision(3)<<count/seconds<<','
        <<pct(50)<<','<<pct(99)<<'\n';
} catch (const exception& e) {
    cerr<<e.what()<<'\n';
    return 1;
}
