#include "kv_store.h"
#include <filesystem>
#include <stdexcept>
#include <system_error>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace {
using std::string;
constexpr unsigned max_field = 16 * 1024 * 1024;

long checked(long result) {
    if (result < 0) throw std::system_error(errno, std::generic_category());
    return result;
}

void append(int fd, const string& bytes) {
    size_t pos = 0;
    while (pos < bytes.size()) {
        auto n = checked(write(fd, bytes.data()+pos, bytes.size()-pos));
        if (!n) throw std::runtime_error("short write");
        pos += n;
    }
}

string pack(uint32_t n) {
    string out;
    for (int i=0; i<4; ++i) out += char(n >> (8*i));
    return out;
}

uint32_t unpack(const string& s, size_t offset) {
    uint32_t n = 0;
    for (int i=3; i>=0; --i) n = (n << 8) | uint8_t(s[offset+i]);
    return n;
}

uint32_t checksum(const string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    return h;
}

string encode(const string& key, const Value& v) {
    if (key.size()>max_field || (v && v->size()>max_field))
        throw std::length_error("field exceeds 16 MiB");
    string header = pack(key.size()) + pack(v ? v->size() : UINT32_MAX);
    string body = key + v.value_or("");
    return header + pack(checksum(header)) + body + pack(checksum(body));
}

string read_at(int fd, int64_t pos, size_t size) {
    string out(size, 0);
    size_t used = 0;
    while (used < size) {
        auto n = checked(pread(fd, out.data()+used, size-used, pos+used));
        if (!n) break;
        used += n;
    }
    out.resize(used);
    return out;
}

struct Record { string key; Value value; int64_t next; };
Record decode(int fd, int64_t pos) {
    auto h = read_at(fd,pos,12);
    if (h.size()!=12) throw std::underflow_error("incomplete header");
    auto k = unpack(h,0), v = unpack(h,4);
    if (checksum(h.substr(0,8))!=unpack(h,8) || k>max_field ||
        (v!=UINT32_MAX && v>max_field)) throw std::runtime_error("bad header");
    size_t len = k + (v==UINT32_MAX ? 0 : v);
    auto body = read_at(fd,pos+12,len+4);
    if (body.size()!=len+4) throw std::underflow_error("incomplete body");
    if (checksum(body.substr(0,len))!=unpack(body,len))
        throw std::runtime_error("bad record checksum");
    Value value;
    if (v!=UINT32_MAX) value = body.substr(k,v);
    return {body.substr(0,k),value,pos+16+int64_t(len)};
}

void sync_directory(const string& dir) {
    int fd = checked(open(dir.c_str(),O_DIRECTORY|O_RDONLY));
    int result = fsync(fd);
    int saved = errno;
    close(fd);
    if (result<0) throw std::system_error(saved,std::generic_category());
}
}

KVStore::KVStore(string directory, size_t flush_bytes)
    : dir(directory), limit(flush_bytes) {
    try {
        std::filesystem::create_directories(dir);
        lock_fd = checked(open((dir+"/LOCK").c_str(),O_CREAT|O_RDWR,0600));
        checked(flock(lock_fd,LOCK_EX|LOCK_NB));
        table_fd = checked(open((dir+"/sorted.sst").c_str(),O_CREAT|O_RDONLY,0600));
        log_fd = checked(open((dir+"/wal.log").c_str(),O_CREAT|O_RDWR|O_APPEND,0600));
        sync_directory(dir);
        auto end = checked(lseek(table_fd,0,SEEK_END));
        for (int64_t p=0; p<end;) {
            auto r = decode(table_fd,p);
            if (!r.value || (!index.empty() && index.rbegin()->first>=r.key))
                throw std::runtime_error("invalid sorted table");
            index[r.key] = p;
            p = r.next;
        }
        end = checked(lseek(log_fd,0,SEEK_END));
        for (int64_t p=0; p<end;) {
            try {
                auto r = decode(log_fd,p);
                pending[r.key] = r.value;
                p = r.next;
            } catch (const std::underflow_error&) {
                checked(ftruncate(log_fd,p));
                checked(fsync(log_fd));
                break;
            }
        }
    } catch (...) { release(); throw; }
}

void KVStore::release() {
    for (int fd : {table_fd,log_fd,lock_fd}) if (fd>=0) close(fd);
}
KVStore::~KVStore() { release(); }
void KVStore::check() {
    if (failed) throw std::runtime_error("I/O failure, reopen store");
}

void KVStore::put(const string& k,const string& v) { update(k,v); }
void KVStore::erase(const string& k) { update(k,std::nullopt); }
void KVStore::update(const string& k,const Value& v) {
    auto bytes = encode(k,v);
    std::lock_guard guard(mutex);
    check();
    try {
        append(log_fd,bytes);
        checked(fsync(log_fd));
        pending[k] = v;
        if (size_t(checked(lseek(log_fd,0,SEEK_END)))>=limit) flush();
    } catch (...) { failed=true; throw; }
}

Value KVStore::get(const string& k) {
    std::lock_guard guard(mutex);
    check();
    if (auto it=pending.find(k); it!=pending.end()) return it->second;
    auto it=index.find(k);
    if (it==index.end()) return {};
    return decode(table_fd,it->second).value;
}

MemTable KVStore::merged(const string& prefix) {
    MemTable result;
    for (auto it=index.lower_bound(prefix); it!=index.end() &&
         it->first.compare(0,prefix.size(),prefix)==0; ++it)
        if (!pending.count(it->first))
            result[it->first] = decode(table_fd,it->second).value;
    for (auto it=pending.lower_bound(prefix); it!=pending.end() &&
         it->first.compare(0,prefix.size(),prefix)==0; ++it)
        if (it->second) result[it->first]=it->second;
    return result;
}

MemTable KVStore::scan(const string& prefix) {
    std::lock_guard guard(mutex);
    check();
    return merged(prefix);
}

void KVStore::compact() {
    std::lock_guard guard(mutex);
    check();
    flush();
}

void KVStore::flush() {
    string tmp=dir+"/sorted.tmp";
    int fd=checked(open(tmp.c_str(),O_CREAT|O_TRUNC|O_RDWR,0600));
    try {
        decltype(index) offsets;
        int64_t pos=0;
        for (const auto& [k,v] : merged("")) {
            offsets[k]=pos;
            auto bytes=encode(k,v);
            append(fd,bytes);
            pos+=bytes.size();
        }
        checked(fsync(fd));
        checked(rename(tmp.c_str(),(dir+"/sorted.sst").c_str()));
        sync_directory(dir);
        // Replaying the old WAL over the new table is idempotent.
        checked(ftruncate(log_fd,0));
        checked(fsync(log_fd));
        index.swap(offsets);
        std::swap(table_fd,fd);
        pending.clear();
        close(fd);
    } catch (...) { close(fd); failed=true; throw; }
}
