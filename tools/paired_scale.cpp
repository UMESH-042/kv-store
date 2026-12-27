// Optional Linux benchmark. Read trials reopen a seeded database.
#include "reference_store.h"
#include <leveldb/write_batch.h>
#include <sys/resource.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <thread>
#include <type_traits>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using std::string;
using std::vector;
using attendance::require;
using Batch = vector<std::pair<string,string>>;

static string key(unsigned n) {
    string s(8,'0');
    for (int i=7;i>=0;--i,n>>=4) s[i]="0123456789abcdef"[n&15];
    return s;
}
static string value(unsigned n) {
    string s(128,'x');
    for (int j=0;j<4;++j) s[j]=char(n>>(8*j));
    return s;
}
static void store(paired::Local& db,const Batch& rows) {
    WriteBatch b;
    for (auto& r:rows) b.put(r.first,r.second);
    db.write(b);
}
static void store(paired::Reference& db,const Batch& rows) {
    db.put_batch(rows);
}
static double us(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double,std::micro>(b-a).count();
}
static uint64_t bytes(const string& path) {
    uint64_t size=0;
    for(auto& e:fs::directory_iterator(path)) if(e.is_regular_file()) size+=e.file_size();
    return size;
}

template<class DB>
void run(const string& path, unsigned n, unsigned trial, unsigned threads, unsigned batch, const string& mode) {
    bool writing = mode=="write";
    auto start=Clock::now();
    DB db(path,mode=="seed" || writing);
    double open=us(start,Clock::now());
    if(mode=="seed") {
        for(unsigned i=0;i<n;) {
            Batch rows;
            while(i<n && rows.size()<4096) {
                rows.emplace_back(key(i*2),value(i));
                ++i;
            }
            store(db,rows);
        }
        db.compact();
        return;
    }
    if(mode=="verify") {
        for(unsigned i=0;i<n;++i)
            require(db.get(key(i*2))==value(i),"reopen mismatch");
        return;
    }

    // Prepare identical per-request inputs outside the timed region.
    unsigned calls=writing?n/batch:100000;
    std::mt19937 rng(42+trial);
    vector<Batch> writes;
    vector<string> keys;
    vector<Value> expected;
    if(writing) {
        writes.resize(calls);
        for(unsigned i=0;i<n;++i) writes[i/batch].emplace_back(key(2*i),value(i));
    } else {
        for(unsigned i=0;i<calls;++i) {
            unsigned id=mode=="hot"?rng()%128:rng()%n;
            keys.push_back(key(2*id+(mode=="miss")));
            expected.push_back(mode=="miss"?Value{}:Value(value(id)));
        }
        for(unsigned i=0;i<10000;++i)
            require(db.get(keys[i])==expected[i],"warmup mismatch");
    }
    vector<double> times(calls);
    vector<Clock::time_point> finish(threads);
    vector<std::exception_ptr> errors(threads);
    vector<std::thread> pool;
    std::atomic<unsigned> ready{0};
    std::atomic<bool> go{false};
    for(unsigned w=0;w<threads;++w) pool.emplace_back([&,w]{
        ++ready;
        while(!go.load()) std::this_thread::yield();
        try {
            for(unsigned j=w;j<calls;j+=threads) {
                Value got;
                auto t=Clock::now();
                if(!writing) got=db.get(keys[j]);
                else if(batch==1) db.put(writes[j][0].first,writes[j][0].second);
                else store(db,writes[j]);
                times[j]=us(t,Clock::now());
                if(!writing) require(got==expected[j],"wrong answer");
            }
            finish[w]=Clock::now();
        } catch(...) {errors[w]=std::current_exception();}
    });
    while(ready.load()<threads) std::this_thread::yield();
    start=Clock::now();
    go=true;
    for(auto& t:pool) t.join();
    for(auto& e:errors) if(e) std::rethrow_exception(e);
    double wall=us(start,*std::max_element(finish.begin(),finish.end()));
    std::sort(times.begin(),times.end());
    rusage usage{};
    require(getrusage(RUSAGE_SELF,&usage)==0,"getrusage");
    std::cout<<std::fixed<<std::setprecision(3)<<open<<','<<wall<<','
             <<(writing?n:calls)*1e6/wall;
    for(int q:{50,95,99}) std::cout<<','<<times[(calls*q-1)/100];
    std::cout<<','<<usage.ru_maxrss<<','<<bytes(path)<<'\n';
}
int main(int argc,char** argv) try {
    require(argc==8,"engine path rows trial workers batch mode");
    string engine=argv[1],path=argv[2],mode=argv[7];
    auto n=attendance::number(argv[3],10000000), t=attendance::number(argv[4],100);
    auto w=attendance::number(argv[5],8), b=attendance::number(argv[6],4096);
    require(n>=128 && n%b==0 && n/b>=w,"invalid dimensions");
    require(engine=="kv"||engine=="leveldb","unknown engine");
    require(mode=="hot"||mode=="random"||mode=="miss"||mode=="write"||mode=="seed"||mode=="verify","mode");
    if(mode=="seed"||mode=="write") require(!fs::exists(path),"need a fresh directory");
    else require(fs::is_directory(path),"missing database");
    if(engine=="kv") run<paired::Local>(path,n,t,w,b,mode);
    else run<paired::Reference>(path,n,t,w,b,mode);
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
