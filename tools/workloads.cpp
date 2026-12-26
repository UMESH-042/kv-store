// Small deterministic application traces. The default target needs only KV-Store.
#include "kv_store.h"
#include "../src/attendance_workload.h"
#ifdef KV_WITH_LEVELDB
#include "reference_store.h"
#endif
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <random>
#include <utility>
#include <stdexcept>
#include <vector>

namespace {
using namespace attendance;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

struct Profile {
    string name;
    int keys, bytes, operations;
};
struct Op {
    char kind;
    int key;
    int value;  // Index in the immutable payload pool, or -1 for absent.
};

// A permutation of 32-bit IDs keeps the printable keys unique but non-sequential.
string key_for(uint32_t i) {
    uint32_t x = i * 2654435761u;
    string out(8,'0');
    for (char& c : out) {
        c="0123456789abcdef"[x>>28];
        x<<=4;
    }
    return out;
}
string payload(int bytes, std::mt19937& engine) {
    string out(bytes,' ');
    for (char& c : out) c=static_cast<char>(engine() & 255u);
    return out;
}
struct Fixture {
    std::vector<string> keys, pool;
    std::vector<int> state;
    std::mt19937 data{100};
    explicit Fixture(const Profile& p) {
        for(int i=0;i<2*p.keys;++i) keys.push_back(key_for(i));
        for(int i=0;i<p.keys;++i) {
            pool.push_back(payload(p.bytes,data));
            state.push_back(i);
        }
    }
    std::vector<Op> trace(const Profile& p,int trial) {
        std::mt19937 rng(42+trial);
        std::vector<Op> result;
        for(int i=0;i<p.operations;++i) {
            int id=static_cast<int>(rng()%p.keys);
            if (p.name=="sessions" && i%10!=0) id%=p.keys/64;
            if (p.name=="catalog" && i%10==0) id+=p.keys;
            char kind='R';
            if (p.name=="inventory") {
                if (i%10==0) { kind='D'; state[id]=-1; }
                if (i%10==1 || i%10==2) {
                    kind='W';
                    state[id]=static_cast<int>(pool.size());
                    pool.push_back(payload(p.bytes,data));
                }
            }
            result.push_back({kind,id,id>=p.keys ? -1 : state[id]});
        }
        return result;
    }
};

template<class Store>
void seed(Store& db,const Fixture& f) {
    for(size_t i=0;i<f.state.size();++i) db.put(f.keys[i],f.pool[i]);
    db.compact();
}
template<class Store>
void measure(Store& db,const string& engine,const Profile& p,const Fixture& f,
             const std::vector<Op>& trace,int trial,std::vector<double>* samples=nullptr) {
    std::vector<double> latency;
    latency.reserve(trace.size());
    const auto begin=Clock::now();
    for(const auto& op:trace) {
        const auto& id=f.keys[op.key];
        Value got;
        auto start=Clock::now();
        if(op.kind=='R') got=db.get(id);
        else if(op.kind=='W') db.put(id,f.pool[op.value]);
        else db.erase(id);
        latency.push_back(std::chrono::duration<double,std::micro>(Clock::now()-start).count());
        if(op.kind=='R' && (op.value<0 ? got.has_value() : (!got || *got!=f.pool[op.value])))
            throw std::runtime_error(engine+" unexpected read in "+p.name);
    }
    auto seconds=std::chrono::duration<double>(Clock::now()-begin).count();
    if(samples) *samples=latency; // Outside the timer, before sorting.
    std::sort(latency.begin(),latency.end());
    const size_t n=latency.size();
    std::cout<<p.name<<','<<engine<<','<<trial+1<<','<<p.keys<<','<<p.bytes<<','<<n<<','
             <<n/seconds<<','<<latency[(n-1)/2]<<','<<latency[(n*99-1)/100]<<std::endl;
}
template<class Store>
void verify(Store& db,const Fixture& f) {
    auto rows=db.scan("");
    size_t count=0;
    for(size_t i=0;i<f.state.size();++i) {
        if(f.state[i]<0) continue;
        ++count;
        const auto& got=rows.at(f.keys[i]);
        require(got && *got==f.pool[f.state[i]],"Unexpected value after reopen");
    }
    require(rows.size()==count,"Unexpected extra keys after reopen");
}
// The comparison workflow builds this driver against older headers too.
// Detect the complete counter API at compile time.
struct Counts { uint64_t operations, requests, syncs; };
template<class Store>
auto counters(Store& db,int) -> decltype(db.write_stats().wal_syncs,std::optional<Counts>{}) {
    const auto s=db.write_stats();
    return Counts{s.operations,s.write_requests,s.wal_syncs};
}
template<class Store>
std::optional<Counts> counters(Store&,long) { return std::nullopt; }

void run(const fs::path& root, Profile p, bool smoke) {
    if(smoke) {p.keys=128; p.operations=200;}
    Fixture f(p);
    const bool inventory=p.name=="inventory";
    std::vector<std::vector<double>> samples(4);
    std::vector<std::vector<Op>> traces(4);
    const auto path=(root/p.name).string();
    {
        KVStore db(path,flush_bytes,cache_bytes);
        seed(db,f);
#ifdef KV_WITH_LEVELDB
        paired::Reference ref(path+"-leveldb",true);
        seed(ref,f);
#endif
    }
    {
        KVStore db(path,flush_bytes,cache_bytes);
#ifdef KV_WITH_LEVELDB
        paired::Reference ref(path+"-leveldb",false);
#endif
        for(int t=0;t<4;++t) {
            auto trace=f.trace(p,t);
#ifdef KV_WITH_LEVELDB
            if(t%2) measure(ref,"leveldb",p,f,trace,t);
#endif
            const auto before=counters(db,0);
            measure(db,"kv",p,f,trace,t,inventory ? &samples[t] : nullptr);
            const auto after=counters(db,0);
            // There is one client and each mutation is a separate request.
            const uint64_t expected=inventory ? trace.size()*3/10 : 0;
            if(before) require(after->operations-before->operations==expected &&
                               after->requests-before->requests==expected &&
                               after->syncs-before->syncs==expected,
                               "Unexpected serial WAL counts in "+p.name);
#ifdef KV_WITH_LEVELDB
            if(!(t%2)) measure(ref,"leveldb",p,f,trace,t);
#endif
            if(inventory) traces[t]=std::move(trace);
        }
    }
    KVStore db(path,flush_bytes,cache_bytes);
    verify(db,f);
#ifdef KV_WITH_LEVELDB
    paired::Reference ref(path+"-leveldb",false);
    verify(ref,f);
#endif
    // Preserve the existing stdout format. Export individual KV calls only
    // after the timers and reopen verification have finished.
    if(inventory) {
        std::ofstream detail;
        detail.exceptions(std::ios::failbit | std::ios::badbit);
        detail.open(root/"inventory-latency.csv");
        detail<<std::fixed<<std::setprecision(3)<<"trial,operation,kind,op_us\n";
        for(size_t t=0;t<traces.size();++t) {
            require(samples[t].size()==traces[t].size(),"Missing inventory samples");
            for(size_t i=0;i<traces[t].size();++i)
                detail<<t+1<<','<<i+1<<','<<traces[t][i].kind<<','<<samples[t][i]<<'\n';
        }
        detail.close();
    }
}
} // namespace

int main(int argc,char** argv) try {
    const bool smoke=argc==3 && string(argv[2])=="--smoke";
    require(argc==2 || smoke,"Usage: workloads NEW_DIRECTORY [--smoke]");
    require(fs::create_directory(argv[1]),"Choose a new directory under an existing parent");
#ifdef KV_WITH_LEVELDB
    std::cerr<<"LevelDB "<<paired::major_version<<'.'<<paired::minor_version<<'\n';
#endif
    std::cout<<std::fixed<<std::setprecision(3)
             <<"profile,engine,trial,keys,value_bytes,ops,ops_s,p50_us,p99_us\n";
    run(argv[1],{"sessions",8192,128,20000},smoke);
    run(argv[1],{"catalog",4096,1024,20000},smoke);
    run(argv[1],{"documents",512,8192,10000},smoke);
    run(argv[1],{"inventory",2048,128,1000},smoke);
    std::cerr<<"Verified all four workloads after reopening\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
