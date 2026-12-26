#include "kv_store.h"
#include "bloom_filter.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <thread>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <cstdlib>
#include <exception>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif
using namespace std;
namespace fs = std::filesystem;
#define require(ok) do { if (!(ok)) throw runtime_error("test failed at line " + to_string(__LINE__) + ": " #ok); } while (false)

size_t count_runs(const fs::path& path) {
    size_t count=0;
    for (const auto& file:fs::directory_iterator(path))
        if (file.path().extension()==".sst") ++count;
    return count;
}

void test_multiple_runs(const fs::path& root) {
    fs::path multi=root/"multi", legacy=root/"legacy", corrupt=root/"corrupt";
    {
        KVStore db(multi.string());
        db.put("user:1","old");
        db.put("user:2","keep");
        db.flush();
        auto first=fs::file_size(multi/"sst-1.sst");
        db.put("user:1","new");
        db.erase("user:2");
        db.flush();
        require(count_runs(multi)==2);
        require(fs::file_size(multi/"sst-1.sst")==first);
        require(db.get("user:1")=="new" && !db.get("user:2"));
    }
    // An unlisted run can be left behind by a crash before manifest publication.
    fs::copy_file(multi/"sst-1.sst",multi/"sst-3.sst");
    {
        KVStore db(multi.string());
        require(db.scan("user:").size()==1);
        require(db.get("user:1")=="new" && !db.get("user:2"));
        db.put("user:3","");
        db.flush(); // safely replaces that unlisted run
        require(db.get("user:3")=="");
        require(count_runs(multi)==3);
        db.compact();
        require(count_runs(multi)==1);
    }
    {
        KVStore db(multi.string(),1);
        require(db.get("user:1")=="new" && !db.get("user:2"));
        for (int i=0;i<8;++i) db.put("user:1",to_string(i));
        require(count_runs(multi)==1);
        require(db.get("user:1")=="7");
    }
    // Reconstruct the v1 layout from a single run without tombstones.
    fs::create_directory(legacy);
    for (const auto& file:fs::directory_iterator(multi))
        if (file.path().extension()==".sst")
            fs::copy_file(file.path(),legacy/"sorted.sst");
    {
        KVStore db(legacy.string());
        require(db.get("user:1")=="7");
        db.erase("user:1");
        db.flush();
    }
    {
        KVStore db(legacy.string());
        require(!db.get("user:1"));
        require(db.get("user:3")=="");
        db.compact();
        require(count_runs(legacy)==1 && !fs::exists(legacy/"sorted.sst"));
    }
    {
        KVStore db(corrupt.string(),1);
        db.put("key","value");
    }
    // Missing manifest-listed SSTables must be reported, never recreated.
    fs::rename(corrupt/"sst-1.sst",corrupt/"saved");
    bool rejected=false;
    try { KVStore db(corrupt.string()); } catch (const runtime_error&) { rejected=true; }
    require(rejected);
    fs::rename(corrupt/"saved",corrupt/"sst-1.sst");
    {
        fstream file(corrupt/"MANIFEST",ios::in|ios::out|ios::binary);
        require(bool(file));
        file.put('X');
    }
    rejected=false;
    try { KVStore db(corrupt.string()); } catch (const runtime_error&) { rejected=true; }
    require(rejected);
}

void test_read_path(const fs::path& root) {
    BloomFilter filter(1000);
    for (int i=0;i<1000;++i) filter.add("present/"+to_string(i));
    for (int i=0;i<1000;++i) require(filter.might_contain("present/"+to_string(i)));
    size_t false_positives=0;
    for (int i=0;i<1000;++i)
        if (filter.might_contain("absent/"+to_string(i))) ++false_positives;
    require(false_positives<50); // Deterministic sample, not a universal bound.
    require(filter.bytes()<=1280);

    auto dir=(root/"read-path").string();
    auto key=[](int i){ return "key/"+to_string(1000+i); };
    string value(128,'v');
    {
        KVStore db(dir,1024*1024,4096);
        for (int i=0;i<400;i+=2) db.put(key(i),value);
        db.flush();
        auto initial=db.stats();
        require(initial.runs==1 && initial.records==200);
        require(initial.index_entries>1 && initial.index_entries<initial.records);
        require(initial.cache_bytes==0 && initial.block_reads==0);

        // The first two keys share a block. Reusing it avoids a block read.
        require(db.get(key(0))==value);
        require(db.get(key(2))==value);
        auto hot=db.stats();
        require(hot.block_reads==1 && hot.cache_hits==1 && hot.cache_misses==1);
        require(hot.cache_bytes>0 && hot.cache_bytes<=4096);
        require(db.get(key(398))==value);
        require(db.get(key(0))==value);
        auto evicted=db.stats();
        require(evicted.block_reads==3 && evicted.cache_evictions>=2);

        for (int i=1;i<399;i+=2) require(!db.get(key(i)));
        auto misses=db.stats();
        require(misses.bloom_negatives>=180);
        require(misses.bloom_checks==203);
        require(misses.block_reads-evicted.block_reads<20);

        auto before_scan=db.stats();
        require(db.scan("key/11").size()==50);
        require(db.scan("key/9").empty());
        auto after_scan=db.stats();
        require(before_scan.cache_bytes==after_scan.cache_bytes &&
                before_scan.block_reads==after_scan.block_reads);
        // Large records occupy one block but exceed the cache budget.
        db.put("large",string(9000,'x'));
        db.erase(key(0));
        db.flush();
        require(!db.get(key(0))); // Bloom filters include tombstones.
        auto before_large=db.stats();
        require(db.get("large")==string(9000,'x'));
        require(db.get("large")==string(9000,'x'));
        auto after_large=db.stats();
        require(after_large.block_reads==before_large.block_reads+2);
        require(after_large.cache_bytes<=4096);
        db.compact();
        require(db.stats().cache_bytes==0 && db.stats().records==200);
        require(!db.get(key(0)) && db.get(key(2))==value);
    }
    {
        KVStore db(dir,1024*1024,8192);
        // Two blocks fit. Touching A before loading C evicts B, not A.
        require(db.get(key(2))==value);
        require(db.get(key(100))==value);
        require(db.get(key(2))==value);
        require(db.get(key(200))==value);
        require(db.get(key(2))==value);
        require(db.get(key(100))==value);
        auto stats=db.stats();
        require(stats.block_reads==4 && stats.cache_hits==2);
        require(stats.cache_evictions==2 && stats.cache_bytes<=8192);
        for (int i=2;i<400;i+=2) require(db.get(key(i))==value);
    }
    {
        KVStore db(dir,1024*1024,0);
        require(db.get(key(2))==value && db.get(key(2))==value);
        auto stats=db.stats();
        require(stats.block_reads==2 && stats.cache_hits==0 && stats.cache_bytes==0);
        require(!db.get(key(0)) && db.get("large")==string(9000,'x'));
    }
}

void test_lookup_index(const fs::path& root) {
    const auto dir=(root/"lookup-index").string();
    // Force a same-tag collision in one block. The second key must not
    // return the first key's value or skip a newer deletion.
    map<unsigned,string> tags;
    string a,b;
    for (int i=0;i<=256;++i) {
        string k="tag/"+to_string(i);
        auto tag=static_cast<unsigned>(BloomFilter::hash(k)>>56);
        if (tags.count(tag)) { a=min(k,tags[tag]); b=max(k,tags[tag]); break; }
        tags[tag]=k;
    }
    require(!a.empty() && a<b);
    {
        KVStore db(dir);
        db.put(a,"first");
        db.put(b,"second");
        db.flush();
        require(db.get(b)=="second");
        require(db.stats().point_decodes==2 && db.stats().lookup_index_bytes>0);
        db.put(a,"updated");
        db.erase(b);
        db.flush();
        require(!db.get(b) && db.get(a)=="updated");
    }
    {
        KVStore db(dir);
        require(!db.get(b));
        db.compact();
        require(!db.get(b) && db.get(a)=="updated");
    }

    // Mixed binary keys, zero padding and equal eight-byte heads across
    // multiple blocks. End a record five bytes before a window boundary.
    const auto run=root/"windows";
    MemTable expected;
    expected[""]=string(256*1024-21,'X');
    expected[string(1,'\0')]="";
    expected[string(2,'\0')]=string(300000,'Y');
    for (int i=0;i<100;++i) {
        string k=string("shared-prefix\0",14)+char(i)+string(i%7,'\0');
        expected[k]=string(2500+11*i,char(i));
    }
    expected["\xFF"]="last"; // Single binary byte, including on signed-char builds.
    {
        KVStore db(run.string(),4*1024*1024);
        for (const auto& row:expected) db.put(row.first,*row.second);
        db.flush();
    }
    for (size_t cache:{0u,8192u}) {
        KVStore db(run.string(),4*1024*1024,cache);
        for (const auto& row:expected) {
            require(db.get(row.first)==row.second);
            auto miss=row.first+"!";
            if (!expected.count(miss)) require(!db.get(miss));
        }
        require(db.scan()==expected);
        require(db.scan("shared").size()==100);
    }
    // Reject both a damaged payload and a cut-off trailer during open.
    const auto file=run/"sst-1.sst";
    auto must_reject=[&] {
        bool failed=false;
        try { KVStore db(run.string()); } catch (const runtime_error&) { failed=true; }
        require(failed);
    };
    {
        fstream out(file,ios::in|ios::out|ios::binary);
        out.seekp(256*1024+100);
        out.put('Z');
        require(out.good());
    }
    must_reject();
    {
        fstream out(file,ios::in|ios::out|ios::binary);
        out.seekp(256*1024+100);
        out.put('Y');
    }
    { KVStore db(run.string()); require(db.get("")==expected.at("")); }
    fs::resize_file(file,fs::file_size(file)-1);
    must_reject();
}

void test_streaming_partial_compaction(const fs::path& root) {
    auto path=root/"partial-merge";
    auto dir=path.string();
    const string large(64*1024,'L');
    uintmax_t base_bytes=0;
    {
        KVStore db(dir);
        db.put("base",large);
        db.put("deleted","old");
        db.put("updated","old");
        db.flush();
        base_bytes=fs::file_size(path/"sst-1.sst");
        db.erase("deleted");
        db.flush();
        for (int i=0;i<6;++i) {
            db.put("recent/"+to_string(i),"v");
            db.flush();
        }
        require(count_runs(path)==8);
        db.put("updated","new");
    }
    fs::copy_file(path/"wal.log",path/"wal-copy");
    {
        KVStore db(dir);
        auto before=db.write_stats();
        db.flush();
        auto after=db.write_stats();
        require(after.compactions==before.compactions+1);
        require(after.merged_runs-before.merged_runs==7);
        require(after.sstable_bytes-before.sstable_bytes<base_bytes);
        require(fs::file_size(path/"sst-1.sst")==base_bytes);
        require(count_runs(path)==2);
        require(db.get("base")==large && !db.get("deleted"));
        require(db.get("updated")=="new");
        require(db.scan().size()==8);
    }
    // Simulate process exit after partial manifest publication, before WAL reset.
    fs::copy_file(path/"wal-copy",path/"wal.log",fs::copy_options::overwrite_existing);
    {
        KVStore db(dir);
        require(!db.get("deleted") && db.get("updated")=="new");
        auto expected=db.scan();
        db.compact();
        require(count_runs(path)==1 && db.scan()==expected);
        require(db.stats().records==expected.size());
    }
    {
        KVStore db(dir);
        require(db.get("base")==large && !db.get("deleted"));
        require(db.get("updated")=="new");
    }
}

template<class Work>
void run_together(int count,Work work) {
    vector<thread> threads;
    vector<exception_ptr> errors(count);
    mutex gate;
    condition_variable cv;
    int ready=0;
    bool go=false;
    auto release_workers=[&] {
        {
            lock_guard lock(gate);
            go=true;
        }
        cv.notify_all();
        for (auto& t:threads) t.join();
    };
    try {
        for (int i=0;i<count;++i) threads.emplace_back([&,i] {
            {
                unique_lock lock(gate);
                if (++ready==count) cv.notify_all();
                cv.wait(lock,[&]{ return go; });
            }
            try { work(i); } catch (...) { errors[i]=current_exception(); }
        });
        unique_lock lock(gate);
        cv.wait(lock,[&]{ return ready==count; });
    } catch (...) {
        release_workers();
        throw;
    }
    release_workers();
    for (const auto& error:errors) if (error) rethrow_exception(error);
}

#ifdef KVSTORE_TEST_FAILPOINTS
bool kv_test_cached_checksums();
extern void (*kv_test_read_hook)();
void test_read_overlap(const fs::path& root) {
    KVStore db((root/"overlap").string());
    db.put("key","value");
    db.flush();
    static mutex gate;
    static condition_variable cv;
    static int inside=0,peak=0;
    // Installed before starting the workers and removed after both have joined.
    kv_test_read_hook=[] {
        unique_lock lock(gate);
        ++inside;
        peak=max(peak,inside);
        cv.notify_all();
        cv.wait_for(lock,chrono::seconds(5),[]{ return peak==2; });
        --inside;
    };
    run_together(2,[&](int id) {
        if (id) { require(db.get("key")=="value"); }
        else { require(db.scan("k").at("key")=="value"); }
    });
    kv_test_read_hook=nullptr;
    require(peak==2);
    cout<<"Overlapping get and scan passed\n";
}
#endif

void test_cache_capacity(const fs::path& root) {
    for (bool large : {false,true}) {
        const int rows=large ? 16 : 6144;
        const size_t size=large ? 48*1024 : 128;
        const auto path=(root/(large ? "large-cache" : "near-capacity")).string();
        auto key=[](int i) { return "customer/"+to_string(100000+i); };
        auto value=[&](int i) {
            string out=to_string(i);
            out.resize(size,char('a'+i%26));
            return out;
        };
        {
            KVStore db(path);
            WriteBatch batch;
            for (int i=0;i<rows;++i) batch.put(key(i),value(i));
            db.write(batch);
            db.flush();
        }
        KVStore db(path);
        run_together(4,[&](int id) {
            for (int i=id;i<rows;i+=4) require(db.get(key(i))==value(i));
        });
        const auto warm=db.stats();
        require(warm.cache_bytes==size_t(rows)*(size+key(0).size()+16));
        require(warm.cache_evictions==0);
        run_together(4,[&](int id) {
            for (int i=id;i<rows;i+=4) require(db.get(key(i))==value(i));
        });
        const auto hot=db.stats();
        require(hot.cache_hits-warm.cache_hits==uint64_t(rows));
        require(hot.block_reads==warm.block_reads && hot.cache_bytes==warm.cache_bytes);
        db.compact();
        require(db.stats().cache_bytes==0);
        require(db.get(key(0))==value(0));
    }
    cout<<"Shared cache capacity and large-value hits passed\n";
}

void test_cache_churn(const fs::path& root) {
    constexpr size_t budget=128*1024;
    auto key=[](int i) { return "item/"+to_string(1000+i); };
    auto value=[](int i) {
        return to_string(i)+string(i%11 ? 4096 : 56*1024,char('A'+i%26));
    };
    KVStore db((root/"churn").string(),4*1024*1024,budget);
    WriteBatch batch;
    for (int i=0;i<128;++i) batch.put(key(i),value(i));
    db.write(batch);
    db.flush();
    run_together(8,[&](int id) {
        for (int i=0;i<384;++i) {
            int n=(i*31+id*17)%128;
            require(db.get(key(n))==value(n));
            if (i%64==0) require(db.stats().cache_bytes<=budget);
        }
    });
    auto stats=db.stats();
    require(stats.cache_evictions>0 && stats.cache_bytes<=budget);
    require(stats.cache_hits+stats.cache_misses==8*384);
    require(stats.cache_misses==stats.block_reads);
    cout<<"Concurrent mixed-size eviction passed\n";
}

void test_readers(const fs::path& root) {
    const auto dir=(root/"readers").string();
    auto key=[](int i) { return "row/"+to_string(10000+i); };
    auto value=[](int i) { return string(128,'v')+to_string(i); };
    {
        KVStore db(dir);
        WriteBatch batch;
        for (int i=0;i<2048;++i) batch.put(key(i),value(i));
        db.write(batch);
        db.flush();
    }
    for (size_t budget:{0u,4096u,131072u,1048576u}) {
        KVStore db(dir,1024*1024,budget);
#ifdef KVSTORE_NO_MMAP
        require(db.stats().mapped_bytes==0);
#endif
        // More workers than counter slots exercise shared slots as well.
        const int workers=budget==131072 ? 36 : 8;
        run_together(workers,[&](int id) {
            for (int n=0;n<512;++n) {
                int i=n%4 ? (n*97+id*37)%2048 : 0;
                require(db.get(key(i))==value(i));
                if (n%128==0) require(db.scan(key(i)).at(key(i))==value(i));
            }
        });
        auto s=db.stats();
        auto total=uint64_t(workers)*512;
        require(s.bloom_checks==total && s.bloom_negatives==0);
        require(s.cache_hits+s.cache_misses==total && s.block_reads==s.cache_misses);
        require(s.point_decodes>=total && s.cache_bytes<=budget);
        if (!budget) require(s.cache_hits==0);
        if (budget==4096) require(s.cache_evictions>0);
        if (budget==1048576) require(s.cache_hits>0);
    }
    cout<<"Concurrent cache and counter checks passed\n";
}

void test_readers_and_publication(const fs::path& root) {
    auto dir=(root/"mixed-readers").string();
    {
        KVStore db(dir,1024*1024,131072);
        db.write(WriteBatch{}.put("stable","v").put("deleted","old"));
        db.flush();
        db.write(WriteBatch{}.erase("deleted").put("pair/a","0").put("pair/b","0"));
        db.flush();
        run_together(7,[&](int id) {
            if (!id) {
                for (int i=1;i<=24;++i) {
                    auto v=to_string(i);
                    db.write(WriteBatch{}.put("pair/a",v).put("pair/b",v));
                    if (i%3==0) db.flush();
                    if (i%8==0) db.compact();
                }
                return;
            }
            for (int i=0;i<256;++i) {
                auto pair=db.scan("pair/");
                require(pair.size()==2 && pair.at("pair/a")==pair.at("pair/b"));
                require(db.get("stable")=="v" && !db.get("deleted"));
                if (i%32==0) {
                    auto s=db.stats();
                    require(s.cache_bytes<=131072 && s.cache_misses==s.block_reads);
                    require(db.write_stats().operations>=5);
                }
            }
        });
    }
    KVStore reopened(dir);
    require(reopened.get("stable")=="v" && !reopened.get("deleted"));
    require(reopened.get("pair/a")=="24" && reopened.get("pair/b")=="24");
    cout<<"Readers with batches, flush, compaction and reopen passed\n";
}

void test_batches(const fs::path& root) {
    const auto path=root/"batches", wal=path/"wal.log";
    const auto dir=path.string();
    const string binary("a\0b",3);
    WriteBatch batch;
    batch.put("left","first").erase("old").put(binary,"").put("left","last")
         .put("right",binary).erase("absent");
    size_t prefix=0;
    MemTable expected;
    {
        KVStore db(dir);
        db.write(WriteBatch{});
        require(db.write_stats().wal_syncs==0);
        db.put("old","preserve");
        prefix=static_cast<size_t>(db.write_stats().wal_bytes);
        require(prefix==16+3+8); // single writes keep the old log format
        db.write(batch);
        const auto stats=db.write_stats();
        require(stats.write_requests==2 && stats.operations==7 && stats.wal_syncs==2);
        require(stats.payload_bytes==11+9+3+3+8+8+6);
        require(db.get("left")=="last" && !db.get("old") && db.get(binary)=="");
        require(db.get("right")==binary && !db.get("absent"));
        expected=db.scan();
        WriteBatch invalid;
        invalid.put("bad","kept out").erase(string(16*1024*1024+1,'x'));
        bool rejected=false;
        try { db.write(invalid); } catch (const length_error&) { rejected=true; }
        require(rejected && db.scan()==expected && db.write_stats().wal_bytes==stats.wal_bytes);
        invalid.clear();
        for (size_t i=0;i<65537;++i) invalid.erase("x");
        rejected=false;
        try { db.write(invalid); } catch (const length_error&) { rejected=true; }
        require(rejected && db.write_stats().wal_syncs==2);
    }
    string bytes;
    {
        ifstream file(wal,ios::binary);
        bytes.assign(istreambuf_iterator<char>(file),istreambuf_iterator<char>());
    }
    require(bytes.size()>prefix+16);
    auto replace_log=[&](const string& data) {
        ofstream out(wal,ios::binary|ios::trunc);
        out.write(data.data(),static_cast<streamsize>(data.size()));
        out.close();
        require(bool(out));
    };
    // Every incomplete prefix must leave the preceding record intact.
    for (size_t cut=prefix;cut<bytes.size();++cut) {
        replace_log(bytes.substr(0,cut));
        KVStore db(dir);
        require(db.scan().size()==1 && db.get("old")=="preserve");
        require(fs::file_size(wal)==prefix);
    }
    for (auto i:{prefix,prefix+5,prefix+13,bytes.size()-1}) {
        auto corrupt=bytes;
        corrupt[i]^=1;
        replace_log(corrupt);
        bool rejected=false;
        try { KVStore db(dir); } catch (const runtime_error&) { rejected=true; }
        require(rejected && fs::file_size(wal)==bytes.size());
    }
    replace_log(bytes);
    {
        KVStore db(dir);
        require(db.scan()==expected);
        db.put("after","legacy");
    }
    {
        KVStore db(dir,1);
        require(db.get("after")=="legacy");
        db.write(batch);
        require(db.write_stats().flushes==1 && db.write_stats().wal_syncs==1);
        db.compact();
    }
    {
        KVStore db(dir);
        expected["after"]="legacy";
        require(db.scan()==expected);
    }
    cout<<"Batch replay, validation and "<<bytes.size()-prefix<<" WAL cut points passed\n";
}

void test_batch_visibility(const fs::path& root) {
    const auto dir=(root/"visibility").string();
    {
        KVStore db(dir,512);
        db.write(WriteBatch{}.put("x","0").put("y","0"));
        exception_ptr error;
        thread writer([&]{
            try {
                for (int i=1;i<=100;++i)
                    db.write(WriteBatch{}.put("x",to_string(i)).put("y",to_string(i)));
            } catch (...) { error=current_exception(); }
        });
        bool consistent=true;
        for (int i=0;i<200;++i) {
            const auto view=db.scan();
            consistent=consistent && view.at("x")==view.at("y");
            if (i%40==0) db.flush();
            this_thread::yield();
        }
        writer.join();
        if (error) rethrow_exception(error);
        require(consistent);
    }
    KVStore db(dir);
    require(db.get("x")=="100" && db.get("y")=="100");
}

#ifdef KVSTORE_TEST_FAILPOINTS
void kv_test_crash_at(const char* stage);
void kv_test_group_size(size_t n);

extern void (*kv_test_before_sync)();

void test_reads_during_sync(const fs::path& root) {
    // A rendezvous proves overlap without imposing a latency target.
    static mutex gate;
    static condition_variable cv;
    static bool entered,observed;
    for(bool inject:{false,true}) {
        const auto dir=(root/(inject ? "during-error" : "during-sync")).string();
        {
            KVStore db(dir);
            db.put("stock","7");
            db.flush();
            db.put("prior","keep");
            auto previous=db.write_stats();
            entered=observed=false;
            kv_test_before_sync=[] {
                unique_lock lock(gate);
                entered=true;
                cv.notify_all();
                require(cv.wait_for(lock,chrono::seconds(10),[]{return observed;}));
            };
            if(inject) kv_test_crash_at("sync_error");
            run_together(2,[&](int id) {
                if(id==0) {
                    bool rejected=false;
                    try {
                        db.write(WriteBatch{}.put("stock","6").put("sale","1").erase("prior"));
                    } catch(const runtime_error& e) {
                        if(string(e.what())!="injected WAL sync failure") throw;
                        rejected=true;
                    }
                    require(rejected==inject);
                } else {
                    {
                        unique_lock lock(gate);
                        require(cv.wait_for(lock,chrono::seconds(10),[]{return entered;}));
                    }
                    require(db.get("stock")=="7" && !db.get("sale"));
                    auto rows=db.scan("");
                    require(rows.size()==2 && rows.at("prior")=="keep" && rows.at("stock")=="7");
                    require(db.write_stats().wal_syncs==previous.wal_syncs);
                    {
                        lock_guard lock(gate);
                        observed=true;
                    }
                    cv.notify_all();
                }
            });
            kv_test_before_sync=nullptr;
            kv_test_crash_at(nullptr);
            if(inject) {
                auto refused=[&](auto op) {
                    try { op(); }
                    catch(const runtime_error& e) { return string(e.what())=="I/O failure, reopen store"; }
                    return false;
                };
                require(refused([&]{db.get("stock");}));
                require(refused([&]{db.scan("");}));
                require(refused([&]{db.flush();}));
                require(refused([&]{db.compact();}));
                require(refused([&]{db.put("later","bad");}));
            } else {
                require(db.write_stats().wal_syncs==previous.wal_syncs+1);
                require(db.get("stock")=="6" && db.get("sale")=="1" && !db.get("prior"));
            }
        }
        // A failed sync may still leave a complete batch on disk.
        KVStore reopened(dir);
        auto s=reopened.scan("");
        require(s.size()==2);
        require((s.at("stock")=="6" && s.count("sale") && s.at("sale")=="1") ||
                (inject && s.at("stock")=="7" && s.count("prior") && s.at("prior")=="keep"));
    }
    cout<<"Reads during WAL sync, atomic publication and sync failure passed\n";
}

void test_concurrent_maintenance(const fs::path& root) {
    const auto dir=(root/"concurrent-maintenance").string();
    {
        KVStore db(dir,512);
        run_together(5,[&](int id) {
            if(id==0 || id==1) {
                for(int i=0;i<32;++i) {
                    auto k=to_string(id)+"/"+to_string(i);
                    db.write(WriteBatch{}.put(k+"/a",k).put(k+"/b",k));
                }
            } else if(id==2) {
                for(int i=0;i<16;++i) db.flush();
            } else if(id==3) {
                for(int i=0;i<12;++i) db.compact();
            } else {
                for(int i=0;i<128;++i) {
                    auto rows=db.scan("");
                    for(auto& item:rows) {
                        auto key=item.first;
                        key.back()=key.back()=='a' ? 'b' : 'a';
                        require(rows.at(key)==item.second);
                    }
                }
            }
        });
        require(db.write_stats().operations==128);
    }
    KVStore reopened(dir);
    auto rows=reopened.scan("");
    require(rows.size()==128);
    for(int id=0;id<2;++id) for(int i=0;i<32;++i) {
        auto k=to_string(id)+"/"+to_string(i);
        require(rows.at(k+"/a")==k && rows.at(k+"/b")==k);
    }
    cout<<"Concurrent commits, flush, compaction and reopen passed\n";
}

void test_group_commit(const fs::path& root) {
    for (bool inject:{false,true}) {
        const auto dir=(root/(inject ? "group-failure" : "group-success")).string();
        {
            KVStore db(dir);
            vector<thread> threads;
            vector<exception_ptr> errors(4);
            kv_test_group_size(4); // deterministic coalescing, only in test builds
            if (inject) kv_test_crash_at("sync_error");
            for (int i=0;i<4;++i) threads.emplace_back([&,i]{
                try {
                    const auto k=to_string(i);
                    if (i%2) db.put(k,k);
                    else db.write(WriteBatch{}.put(k,k).put("extra"+k,""));
                } catch (...) { errors[i]=current_exception(); }
            });
            for (auto& t:threads) t.join();
            kv_test_group_size(0);
            kv_test_crash_at(nullptr);
            for (const auto& e:errors) {
                require(bool(e)==inject);
                if (e) {
                    try { rethrow_exception(e); }
                    catch (const runtime_error& err) {
                        require(string(err.what())=="injected WAL sync failure");
                    }
                }
            }
            if (inject) {
                bool refused=false;
                try { db.put("later","bad"); } catch (const runtime_error&) { refused=true; }
                require(refused);
            } else {
                auto s=db.write_stats();
                require(s.operations==6 && s.write_requests==4);
                require(s.wal_syncs==1 && s.max_group_requests==4);
            }
        }
        KVStore reopened(dir);
        require(!reopened.get("later"));
        if (!inject) {
            require(reopened.scan().size()==6);
            for (int i=0;i<4;++i) require(reopened.get(to_string(i))==to_string(i));
        }
    }
    cout<<"Shared sync and group error propagation passed\n";
}


void test_publication_crashes(const fs::path& root,const string& program) {
    for (const string stage:{"run_published","manifest_published","wal_reset","wal_synced"}) {
        auto path=root/stage;
        auto dir=path.string();
        MemTable expected;
        {
            KVStore db(dir);
            db.put("stable","keep");
            db.put("deleted","old");
            db.flush();
            db.put("updated","old");
            db.flush();
            expected=db.scan();
            expected.erase("deleted");
            expected["updated"]="new";
            expected["fresh"]="";
            if (stage!="wal_synced")
                db.write(WriteBatch{}.erase("deleted").put("updated","new").put("fresh",""));
        }
#ifdef _WIN32
        string quoted="\""+dir+"\"";
        require(_spawnl(_P_WAIT,program.c_str(),"kv-tests","--publication-crash",
                        quoted.c_str(),stage.c_str(),(char*)nullptr)==86);
#else
        auto child=fork();
        require(child>=0);
        if (!child) {
            execl(program.c_str(),"kv-tests","--publication-crash",
                  dir.c_str(),stage.c_str(),(char*)nullptr);
            _exit(127);
        }
        int status;
        require(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==86);
#endif
        require((fs::file_size(path/"wal.log")==0)==(stage=="wal_reset"));
        {
            KVStore db(dir);
            require(db.stats().runs==((stage=="run_published" || stage=="wal_synced") ? 2 : 1));
            require(db.scan()==expected);
            require(!db.get("deleted") && db.get("updated")=="new" && db.get("fresh")=="");
            db.compact();
        }
        {
            KVStore db(dir);
            require(db.scan()==expected && db.stats().runs==1);
        }
        cout<<"Recovery after abrupt exit at "<<stage<<" passed\n";
    }
}
#endif

int main(int argc,char** argv) try {
#ifdef KVSTORE_TEST_FAILPOINTS
    if (argc==4 && string(argv[1])=="--publication-crash") {
        KVStore db(argv[2]);
        kv_test_crash_at(argv[3]);
        if (string(argv[3])=="wal_synced")
            db.write(WriteBatch{}.erase("deleted").put("updated","new").put("fresh",""));
        else db.compact();
        return 87; // The parent expects exit code 86 from the failpoint.
    }
#endif
    if (argc==3 && string(argv[1])=="--child") {
        KVStore db(argv[2]);
        db.put("durable","yes");
        std::_Exit(0);
    }
    auto path=fs::temp_directory_path()/("kv-test-"+to_string(random_device{}()));
    require(fs::create_directory(path));
    string dir=path.string(), wal=dir+"/wal.log";
    string binary("a\0b",3);
    {
        KVStore db(dir);
        bool locked=false;
        try { KVStore second(dir); } catch (const system_error&) { locked=true; }
        require(locked);
        db.put(binary,binary);
        db.put("","");
        db.put("ab","first");
        db.compact();
        db.put("ab","second");
        db.erase("");
        require(!db.get("") && db.scan("a").size()==2);
    }
    fs::copy_file(wal,dir+"/backup");
    {
        KVStore db(dir);
        require(db.get(binary)==binary && db.get("ab")=="second");
        db.compact();
    }
    // Simulate a crash between publishing the table and resetting the WAL.
    fs::copy_file(dir+"/backup",wal,fs::copy_options::overwrite_existing);
#ifdef _WIN32
    string quoted="\""+dir+"\"";
    require(_spawnl(_P_WAIT,argv[0],"kv-tests","--child",quoted.c_str(),(char*)nullptr)==0);
#else
    auto child=fork();
    require(child>=0);
    if (!child) {
        KVStore db(dir);
        db.put("durable","yes");
        _exit(0);
    }
    int status;
    require(waitpid(child,&status,0)==child && status==0);
#endif
    auto valid=fs::file_size(wal);
    { KVStore db(dir); db.put("partial","lost"); }
    fs::resize_file(wal,fs::file_size(wal)-2);
    {
        KVStore db(dir,256);
        require(fs::file_size(wal)==valid && !db.get("partial"));
        require(!db.get("") && db.get("durable")=="yes");
        MemTable ref=db.scan();
        mt19937 rng(42);
        for (int i=0;i<1000;i++) {
            string k=to_string(rng()%80);
            if (rng()%3) { db.put(k,to_string(i)); ref[k]=to_string(i); }
            else { db.erase(k); ref.erase(k); }
            require(db.scan()==ref);
        }
        vector<thread> threads;
        vector<exception_ptr> errors(4);
        for (int i=0;i<4;i++) threads.emplace_back([&,i] {
            try {
                for (int j=0;j<40;j++) db.put("thread/"+to_string(i*40+j),"v");
            } catch (...) { errors[i]=current_exception(); }
        });
        for (auto& t:threads) t.join();
        for (const auto& error:errors) if (error) rethrow_exception(error);
        db.compact();
        db.put("damage","x");
    }
    { KVStore db(dir); require(db.scan("thread/").size()==160); }
    fstream file(wal,ios::binary|ios::in|ios::out);
    file.seekp(12);
    file.put('X');
    file.close();
    bool rejected=false;
    try { KVStore db(dir); } catch (const runtime_error&) { rejected=true; }
    require(rejected);
    test_cache_capacity(path);
    test_cache_churn(path);
    test_readers(path);
    test_readers_and_publication(path);
    test_batches(path);
    test_batch_visibility(path);
    test_multiple_runs(path);
    test_read_path(path);
    test_lookup_index(path);
    test_streaming_partial_compaction(path);
#ifdef KVSTORE_TEST_FAILPOINTS
    require(kv_test_cached_checksums());
    test_read_overlap(path);
    test_reads_during_sync(path);
    test_concurrent_maintenance(path);
    test_group_commit(path);
    test_publication_crashes(path,fs::absolute(argv[0]).string());
#endif
    fs::remove_all(dir);
    cout<<"All checks passed\n";
} catch (const std::exception& e) {
    cerr << "Test failure: " << e.what() << '\n';
    return 1;
}
