#include "kv_store.h"
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace std;
namespace fs = std::filesystem;
void require(bool ok) { if (!ok) throw runtime_error("test failed"); }

int main() {
    char path[]="/tmp/kv-XXXXXX";
    require(mkdtemp(path));
    string dir=path, wal=dir+"/wal.log";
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
    auto child=fork();
    require(child>=0);
    if (!child) {
        KVStore db(dir);
        db.put("durable","yes");
        _exit(0);
    }
    int status;
    require(waitpid(child,&status,0)==child && status==0);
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
    fs::remove_all(dir);
    cout<<"All checks passed\n";
}
