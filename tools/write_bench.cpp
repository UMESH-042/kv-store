// Same workload compiled against a pre-batch checkout or the current engine.
#include "kv_store.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <thread>

using Clock=std::chrono::steady_clock;
using std::string;

namespace {
size_t number(const char* s,size_t upper) {
    size_t used=0;
    const auto value=std::stoull(s,&used);
    if (used!=string(s).size() || !value || value>upper)
        throw std::invalid_argument("number outside supported range");
    return static_cast<size_t>(value);
}
string key(size_t i) { return "order/"+std::to_string(1000000+i); }
string value(size_t i) { return string(121,'x')+std::to_string(1000000+i); }
}

int main(int argc,char** argv) try {
    if (argc!=5) throw std::invalid_argument("write-bench NEW_DIR ROWS THREADS BATCH_SIZE");
    const string dir=argv[1];
    const size_t rows=number(argv[2],100000), workers=number(argv[3],32), width=number(argv[4],256);
    if (rows%(workers*width)) throw std::invalid_argument("use equal full batches per worker");
#ifdef KV_BENCH_LEGACY
    if (width!=1) throw std::invalid_argument("baseline only supports single writes");
#endif
    if (!std::filesystem::create_directory(dir)) throw std::runtime_error("choose a fresh directory");
    std::vector<std::pair<string,string>> records;
    for (size_t i=0;i<rows;++i) records.emplace_back(key(i),value(i));
    const size_t requests=rows/width;
    std::vector<double> latency(requests);
    std::vector<std::exception_ptr> errors(workers);
    std::atomic<size_t> ready{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> pool;
    double seconds=0;
    size_t syncs=requests; // The pre-batch implementation syncs each put.
    {
        KVStore db(dir,64*1024*1024);
        auto writer=[&](size_t worker) {
            ++ready;
            while (!go.load()) std::this_thread::yield();
            try {
                for (size_t i=worker;i<requests;i+=workers) {
                    const auto begin=Clock::now();
                    if (width==1) db.put(records[i].first,records[i].second);
#ifndef KV_BENCH_LEGACY
                    else {
                        WriteBatch batch;
                        for (size_t j=i*width;j<(i+1)*width;++j)
                            batch.put(records[j].first,records[j].second);
                        db.write(batch);
                    }
#endif
                    latency[i]=std::chrono::duration<double,std::micro>(Clock::now()-begin).count();
                }
            } catch (...) { errors[worker]=std::current_exception(); }
        };
        try {
            for (size_t i=0;i<workers;++i) pool.emplace_back(writer,i);
        } catch (...) {
            go=true;
            for (auto& t:pool) t.join();
            throw;
        }
        while (ready.load()!=workers) std::this_thread::yield();
        const auto begin=Clock::now();
        go=true;
        for (auto& t:pool) t.join();
        seconds=std::chrono::duration<double>(Clock::now()-begin).count();
        for (const auto& error:errors) if (error) std::rethrow_exception(error);
        const auto s=db.write_stats();
        if (s.flushes || s.compactions) throw std::runtime_error("unexpected maintenance");
#ifndef KV_BENCH_LEGACY
        syncs=static_cast<size_t>(s.wal_syncs);
        if (!syncs || syncs>requests || s.operations!=rows || s.write_requests!=requests)
            throw std::runtime_error("invalid commit counters");
#endif
    }
    KVStore reopened(dir);
    for (const auto& kv:records)
        if (reopened.get(kv.first)!=kv.second) throw std::runtime_error("reopen mismatch");
    std::sort(latency.begin(),latency.end());
    std::cout<<std::fixed<<std::setprecision(2)<<rows<<','<<workers<<','<<width<<','
             <<requests<<','<<syncs<<','<<static_cast<double>(rows)/seconds<<','
             <<latency[(requests-1)/2]<<','<<latency[(requests*99+99)/100-1]<<'\n';
} catch (const std::exception& e) {
    std::cerr<<"Write benchmark failed: "<<e.what()<<'\n';
    return 1;
}
