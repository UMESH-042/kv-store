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

constexpr size_t max_runs = 8;

string run_name(uint32_t id) {
    if (id==0) return "sorted.sst"; // Original single-table format.
    return "sst-"+std::to_string(id)+".sst";
}

template <typename Writer>
void atomic_write(const string& dir, const string& name, Writer writer) {
    string path=dir+"/"+name, tmp=path+".tmp";
    int fd=files::acquire(tmp,files::Mode::temporary);
    try {
        writer(fd);
        files::sync(fd);
    } catch (...) {
        files::release(fd);
        throw;
    }
    // Windows requires the replacement source and destination to be closed.
    files::release(fd);
    files::replace(tmp,path);
    files::sync_directory(dir);
}

std::vector<uint32_t> read_manifest(const string& dir) {
    string path=dir+"/MANIFEST";
    if (!std::filesystem::exists(path)) {
        // Upgrade a v1 store using its original sorted table if present.
        if (std::filesystem::exists(dir+"/sorted.sst")) return {0};
        return {};
    }
    int fd=files::acquire(path,files::Mode::table);
    string bytes;
    try {
        auto length=files::end(fd);
        if (length<12 || length>int64_t(12+4*max_runs))
            throw std::runtime_error("invalid manifest length");
        bytes=read_at(fd,0,static_cast<size_t>(length));
        if (bytes.size()!=static_cast<size_t>(length))
            throw std::runtime_error("short manifest read");
    } catch (...) {
        files::release(fd);
        throw;
    }
    files::release(fd);
    if (bytes.substr(0,4)!="KV01" || checksum(bytes.substr(0,bytes.size()-4))!=
        unpack(bytes,bytes.size()-4))
        throw std::runtime_error("invalid manifest checksum or version");
    auto count=unpack(bytes,4);
    if (count==0 || count>max_runs || bytes.size()!=12+4*count)
        throw std::runtime_error("invalid manifest count");
    std::vector<uint32_t> ids;
    for (uint32_t i=0; i<count; ++i) {
        auto id=unpack(bytes,8+4*i);
        if (!ids.empty() && id<=ids.back())
            throw std::runtime_error("invalid manifest order");
        ids.push_back(id);
    }
    return ids;
}

void write_manifest(const string& dir,const std::vector<uint32_t>& ids) {
    string bytes="KV01"+pack(static_cast<uint32_t>(ids.size()));
    for (auto id:ids) bytes+=pack(id);
    bytes+=pack(checksum(bytes));
    atomic_write(dir,"MANIFEST",[&](int fd){ append(fd,bytes); });
}
}

struct KVStore::Table {
    uint32_t id;
    int fd=-1;
    std::map<string,int64_t> index;
    explicit Table(uint32_t n):id(n) {}
    ~Table() { if (fd>=0) files::release(fd); }
};

std::unique_ptr<KVStore::Table> KVStore::open_table(uint32_t id) {
    auto table=std::make_unique<Table>(id);
    table->fd=files::acquire(dir+"/"+run_name(id),files::Mode::table);
    auto end=files::end(table->fd);
    for (int64_t p=0;p<end;) {
        auto r=decode(table->fd,p);
        if (!table->index.empty() && table->index.rbegin()->first>=r.key)
            throw std::runtime_error("invalid sorted table order");
        table->index.emplace(std::move(r.key),p);
        p=r.next;
    }
    return table;
}

KVStore::KVStore(string directory, size_t flush_bytes)
    : dir(directory), limit(flush_bytes) {
    try {
        std::filesystem::create_directories(dir);
        lock_fd = files::acquire(dir+"/LOCK",files::Mode::lock);
        log_fd = files::acquire(dir+"/wal.log",files::Mode::log);
        files::sync_directory(dir);
        for (auto id:read_manifest(dir)) tables.push_back(open_table(id));
        auto end=files::end(log_fd);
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
    tables.clear();
    for (int fd : {log_fd,lock_fd}) if (fd>=0) files::release(fd);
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
        if (size_t(files::end(log_fd))>=limit) flush_pending();
    } catch (...) { failed=true; throw; }
}

Value KVStore::get(const string& k) {
    std::lock_guard guard(mutex);
    check();
    if (auto it=pending.find(k); it!=pending.end()) return it->second;
    for (auto table=tables.rbegin();table!=tables.rend();++table) {
        auto it=(*table)->index.find(k);
        if (it!=(*table)->index.end())
            return decode((*table)->fd,it->second).value;
    }
    return {};
}

MemTable KVStore::merged(const string& prefix) {
    MemTable result;
    // Newer entries override older entries, including deletion tombstones.
    for (const auto& table:tables) {
        for (auto it=table->index.lower_bound(prefix);it!=table->index.end() &&
             it->first.compare(0,prefix.size(),prefix)==0;++it)
            result[it->first]=decode(table->fd,it->second).value;
    }
    for (auto it=pending.lower_bound(prefix);it!=pending.end() &&
         it->first.compare(0,prefix.size(),prefix)==0;++it)
        result[it->first]=it->second;
    for (auto it=result.begin();it!=result.end();) {
        if (!it->second) it=result.erase(it);
        else ++it;
    }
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
    if (tables.empty() && pending.empty()) return;
    publish(merged(""),true);
}

void KVStore::flush() {
    std::lock_guard guard(mutex);
    check();
    flush_pending();
}

void KVStore::flush_pending() {
    if (pending.empty()) return;
    if (tables.size()>=max_runs) {
        publish(merged(""),true);
    } else {
        // Only the current MemTable is written. Preserve tombstones.
        publish(pending,false);
    }
}

void KVStore::publish(const MemTable& rows, bool replace_all) {
    try {
        if (!tables.empty() && tables.back()->id==UINT32_MAX)
            throw std::overflow_error("SSTable generation exhausted");
        uint32_t id=tables.empty() ? 1 : tables.back()->id+1;
        atomic_write(dir,run_name(id),[&](int fd){
            for (const auto& [key,value]:rows) append(fd,encode(key,value));
        });
        auto next=open_table(id);

        std::vector<uint32_t> ids;
        if (!replace_all)
            for (const auto& table:tables) ids.push_back(table->id);
        ids.push_back(id);

        // Publication is the commit point. Unlisted runs are never read.
        write_manifest(dir,ids);
        // A crash before this reset is safe: WAL replay is idempotent.
        files::truncate(log_fd,0);
        files::sync(log_fd);
        if (replace_all) {
            auto obsolete=std::move(tables);
            tables.clear();
            tables.push_back(std::move(next));
            // Close old handles before deleting obsolete files (Windows).
            for (auto& table:obsolete) {
                auto name=run_name(table->id);
                table.reset();
                std::error_code ignored;
                std::filesystem::remove(dir+"/"+name,ignored);
            }
        } else {
            tables.push_back(std::move(next));
        }
        pending.clear();
    } catch (...) {
        failed=true;
        throw;
    }
}
