#include "kv_store.h"
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <iostream>
#include <cstdlib>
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

int main(int argc,char** argv) try {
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
        for (int i=0;i<4;i++) threads.emplace_back([&,i] {
            for (int j=0;j<40;j++) db.put("thread/"+to_string(i*40+j),"v");
        });
        for (auto& t:threads) t.join();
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
    test_multiple_runs(path);
    fs::remove_all(dir);
    cout<<"All checks passed\n";
} catch (const std::exception& e) {
    cerr << "Test failure: " << e.what() << '\n';
    return 1;
}
