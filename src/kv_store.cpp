#include "kv_store.h"
#include <filesystem>
#include <stdexcept>
#include <system_error>
#include "files.h"

namespace {
using std::string;
constexpr unsigned max_field = 16 * 1024 * 1024;

void append(int fd, const string& bytes) {
    size_t pos = 0;
    while (pos < bytes.size()) {
        auto n = files::write(fd, bytes.data()+pos, bytes.size()-pos);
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
    string header = pack(static_cast<uint32_t>(key.size())) +
        pack(v ? static_cast<uint32_t>(v->size()) : UINT32_MAX);
    string body = key + v.value_or("");
    return header + pack(checksum(header)) + body + pack(checksum(body));
}

string read_at(int fd, int64_t pos, size_t size) {
    string out(size, 0);
    size_t used = 0;
    while (used < size) {
        auto n = files::read(fd, out.data()+used, size-used, pos+used);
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

}

KVStore::KVStore(string directory, size_t flush_bytes)
    : dir(directory), limit(flush_bytes) {
    try {
        std::filesystem::create_directories(dir);
        lock_fd = files::acquire(dir+"/LOCK",files::Mode::lock);
        table_fd = files::acquire(dir+"/sorted.sst",files::Mode::table);
        log_fd = files::acquire(dir+"/wal.log",files::Mode::log);
        files::sync_directory(dir);
        auto end = files::end(table_fd);
        for (int64_t p=0; p<end;) {
            auto r = decode(table_fd,p);
            if (!r.value || (!index.empty() && index.rbegin()->first>=r.key))
                throw std::runtime_error("invalid sorted table");
            index[r.key] = p;
            p = r.next;
        }
        end = files::end(log_fd);
        for (int64_t p=0; p<end;) {
            try {
                auto r = decode(log_fd,p);
                pending[r.key] = r.value;
                p = r.next;
            } catch (const std::underflow_error&) {
                files::truncate(log_fd,p);
                files::sync(log_fd);
                break;
            }
        }
    } catch (...) { release(); throw; }
}

void KVStore::release() {
    for (int fd : {table_fd,log_fd,lock_fd}) if (fd>=0) files::release(fd);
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
        files::end(log_fd);
        append(log_fd,bytes);
        files::sync(log_fd);
        pending[k] = v;
        if (size_t(files::end(log_fd))>=limit) flush();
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
    int fd=-1;
    try {
        fd=files::acquire(tmp,files::Mode::temporary);
        decltype(index) offsets;
        int64_t pos=0;
        for (const auto& [k,v] : merged("")) {
            offsets[k]=pos;
            auto bytes=encode(k,v);
            append(fd,bytes);
            pos+=bytes.size();
        }
        files::sync(fd);
        // The store mutex and exclusive LOCK protect the entire replacement.
        // Windows may refuse to replace an open destination, even with delete sharing.
        files::release(fd);
        fd=-1;
        files::release(table_fd);
        table_fd=-1;
        files::replace(tmp,dir+"/sorted.sst");
        files::sync_directory(dir);
        table_fd=files::acquire(dir+"/sorted.sst",files::Mode::table);
        // Replaying the old WAL over the new table is idempotent.
        files::truncate(log_fd,0);
        files::sync(log_fd);
        index.swap(offsets);
        pending.clear();
    } catch (...) {
        if (fd>=0) files::release(fd);
        failed=true;
        throw;
    }
}
