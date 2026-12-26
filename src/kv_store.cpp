#include "kv_store.h"
#include <filesystem>
#include <stdexcept>
#include <system_error>
#include "files.h"
#include "table_mapping.h"
#include "bloom_filter.h"
#include "block_cache.h"
#include <algorithm>
#include <string_view>
#include <queue>
#include <limits>
#include <cstdlib>
#include <array>
#include <condition_variable>
#include <exception>
#ifdef KVSTORE_TEST_FAILPOINTS
#include <chrono>
#endif

namespace {
using std::string;
constexpr unsigned max_field = 16 * 1024 * 1024;
constexpr uint32_t batch_marker = UINT32_MAX; // Impossible legacy key length.
constexpr size_t max_batch_bytes = 64 * 1024 * 1024;
constexpr size_t max_batch_ops = 65536;
constexpr size_t group_bytes = 1024 * 1024;
constexpr size_t group_requests = 64;

#ifdef KVSTORE_TEST_FAILPOINTS
const char* crash_point=nullptr;
size_t test_waiters=0;
void crash_after(const char* stage) {
    if (crash_point && std::string_view(crash_point)==stage) std::_Exit(86);
}
#else
void crash_after(const char*) {}
#endif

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

uint32_t unpack(std::string_view s, size_t offset) {
    uint32_t n = 0;
    for (int i=3; i>=0; --i) n = (n << 8) | uint8_t(s[offset+i]);
    return n;
}

uint32_t checksum(std::string_view s) {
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
struct Header {
    uint32_t key_len, value_len;
    size_t body_len() const {
        return size_t(key_len)+(value_len==UINT32_MAX ? 0 : value_len);
    }
};
Header parse_header(std::string_view h) {
    if (h.size()!=12) throw std::underflow_error("incomplete header");
    auto k=unpack(h,0), v=unpack(h,4);
    if (checksum(h.substr(0,8))!=unpack(h,8) || k>max_field ||
        (v!=UINT32_MAX && v>max_field)) throw std::runtime_error("bad header");
    return {k,v};
}

void verify_body(const Header& h,std::string_view body) {
    size_t len=h.body_len();
    if (body.size()!=len+4) throw std::underflow_error("incomplete body");
    if (checksum(body.substr(0,len))!=unpack(body,len))
        throw std::runtime_error("bad record checksum");
}

Record parse_body(const Header& h,std::string_view body,int64_t pos) {
    verify_body(h,body);
    Value value;
    if (h.value_len!=UINT32_MAX) value=string(body.substr(h.key_len,h.value_len));
    return {string(body.substr(0,h.key_len)),std::move(value),pos+16+int64_t(h.body_len())};
}

Record decode_block(std::string_view bytes,size_t pos) {
    auto h=parse_header(bytes.substr(pos,12));
    return parse_body(h,bytes.substr(pos+12,h.body_len()+4),int64_t(pos));
}

// Only incomplete outer frames may be truncated. A malformed inner record
// inside a complete frame is corruption, even if it reports a short read.
int64_t replay_one(int fd, int64_t pos, int64_t end, MemTable& pending) {
    const auto header=read_at(fd,pos,12);
    if (header.size()!=12) throw std::underflow_error("incomplete WAL header");
    if (unpack(header,0)!=batch_marker) {
        const auto h=parse_header(header);
        auto r=parse_body(h,read_at(fd,pos+12,h.body_len()+4),pos);
        pending[std::move(r.key)]=std::move(r.value);
        return r.next;
    }
    const size_t size=unpack(header,4);
    if (checksum(std::string_view(header).substr(0,8))!=unpack(header,8) ||
        size<32 || size>max_batch_bytes)
        throw std::runtime_error("bad batch header");
    if (end-pos<static_cast<int64_t>(size+16))
        throw std::underflow_error("incomplete WAL batch");
    const auto frame=read_at(fd,pos+12,size+4);
    if (frame.size()!=size+4) throw std::runtime_error("short batch read");
    const auto body=std::string_view(frame).substr(0,size);
    if (checksum(body)!=unpack(frame,size)) throw std::runtime_error("bad batch checksum");
    size_t count=0;
    try {
        for (size_t offset=0;offset<size;) {
            if (++count>max_batch_ops) throw std::runtime_error("too many batch entries");
            auto r=decode_block(body,offset);
            pending[std::move(r.key)]=std::move(r.value);
            offset=static_cast<size_t>(r.next);
        }
    } catch (const std::underflow_error&) {
        throw std::runtime_error("malformed batch entry");
    }
    if (count<2) throw std::runtime_error("invalid batch count");
    return pos+static_cast<int64_t>(size+16);
}

constexpr size_t block_target=4096;

constexpr size_t max_runs = 8;

uint64_t saturating_add(uint64_t a,uint64_t b) {
    return b>std::numeric_limits<uint64_t>::max()-a ?
        std::numeric_limits<uint64_t>::max() : a+b;
}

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

#ifdef KVSTORE_TEST_FAILPOINTS
// Inject damage before publication to verify that validating one record
// cannot authorize a different record or a later allocation.
bool kv_test_cached_checksums() {
    auto good=encode("a",string("ok"));
    auto damaged=encode("b",string("bad"));
    damaged[13]^=1;
    KVLoadedBlock pair(good+damaged);
    int validations=0;
    auto read=[&](const KVLoadedBlock& block,size_t index,size_t offset) {
        auto record=std::string_view(block.data).substr(offset);
        auto h=parse_header(record.substr(0,12));
        block.verify_record(index,[&]{
            ++validations;
            verify_body(h,record.substr(12,h.body_len()+4));
        });
    };
    read(pair,0,0);
    read(pair,0,0);
    if (validations!=1) return false;
    for (int i=0;i<2;++i) {
        try { read(pair,1,good.size()); return false; }
        catch (const std::runtime_error&) {}
    }
    KVLoadedBlock reloaded(damaged);
    try { read(reloaded,0,0); return false; }
    catch (const std::runtime_error&) {}
    return validations==4;
}

void (*kv_test_read_hook)()=nullptr;
void (*kv_test_before_sync)()=nullptr;
void kv_test_group_size(size_t n) { test_waiters=n; }
void kv_test_crash_at(const char* stage) { crash_point=stage; }
#endif

struct KVStore::Table {
    struct Block {
        string first;
        int64_t offset;
        size_t bytes;
        size_t begin; // First record in the parallel tag and offset arrays.
        mutable BlockCache::Slot cached{};
    };
    // Only starts within a block are stored. Oversized records start at zero.
    static_assert(block_target<=UINT16_MAX);
    string tags;
    std::vector<uint16_t> offsets;
    uint32_t id;
    int fd=-1;
    TableMapping mapping;
#ifdef _WIN32
    mutable std::mutex position;
#endif
    string read_block(const Block& block) const {
#ifdef _WIN32
        // The CRT seek and read share a file position. Protect all short reads.
        std::lock_guard guard(position);
#endif
        return read_at(fd,block.offset,block.bytes);
    }
    std::vector<Block> blocks;
    string last_key;
    size_t common=0;
    std::vector<uint64_t> heads;
    size_t records=0;
    uint64_t file_bytes=0;
    BloomFilter bloom;
    explicit Table(uint32_t n):id(n) {}
    ~Table() { if (fd>=0) files::release(fd); }

    // Pack up to eight bytes in lexical order, skipping the shared prefix.
    // Equal heads (including zero-padded binary keys) need a full comparison.
    uint64_t head(const string& key) const {
        uint64_t n=0;
        for (size_t i=0;i<8;++i) {
            n<<=8;
            if (common+i<key.size()) n|=static_cast<unsigned char>(key[common+i]);
        }
        return n;
    }

    void index_heads() {
        if (blocks.empty()) return;
        const auto& first=blocks.front().first;
        while (common<first.size() && common<last_key.size() &&
               first[common]==last_key[common]) ++common;
        heads.reserve(blocks.size());
        for (const auto& b:blocks) heads.push_back(head(b.first));
    }

    // The range check in get guarantees the query shares the run prefix.
    // Scans can start outside the range and always use block_for instead.
    size_t point_block(const string& key) const {
        const auto target=head(key);
        const auto end=std::upper_bound(heads.begin(),heads.end(),target);
        if (end==heads.begin()) return 0;
        size_t hi=static_cast<size_t>(end-heads.begin());
        if (heads[hi-1]!=target || blocks[hi-1].first<=key) return hi-1;
        // Only equal heads can still straddle the target. Keep tie-breaking
        // bounded even when a long common prefix makes many heads identical.
        size_t lo=static_cast<size_t>(std::lower_bound(heads.begin(),end,target)-heads.begin());
        while (lo<hi) {
            size_t mid=lo+(hi-lo)/2;
            if (blocks[mid].first<=key) lo=mid+1;
            else hi=mid;
        }
        return lo ? lo-1 : 0;
    }

    size_t block_for(const string& key) const {
        auto it=std::upper_bound(blocks.begin(),blocks.end(),key,
            [](const string& k,const Block& b){ return k<b.first; });
        return it==blocks.begin() ? 0 : size_t(it-blocks.begin()-1);
    }
};

std::unique_ptr<KVStore::Table> KVStore::open_table(uint32_t id) {
    auto table=std::make_unique<Table>(id);
    table->fd=files::acquire(dir+"/"+run_name(id),files::Mode::table);
    auto end=files::end(table->fd);
    table->file_bytes=static_cast<uint64_t>(end);
    // Rebuild indexes from the existing format. Validate every record, but
    // read sequential windows instead of issuing two I/O calls per record.
    constexpr size_t window=256*1024;
    string buffer;
    size_t cursor=0;
    std::vector<uint64_t> hashes;
    for (int64_t p=0;p<end;) {
        auto ensure=[&](size_t needed) {
            if (buffer.size()-cursor>=needed) return;
            if (end-p<static_cast<int64_t>(needed))
                throw std::underflow_error("incomplete sorted record");
            size_t n=static_cast<size_t>(std::min<int64_t>(end-p,std::max(window,needed)));
            buffer=read_at(table->fd,p,n);
            cursor=0;
            if (buffer.size()!=n) throw std::underflow_error("incomplete sorted table");
        };
        ensure(12);
        const auto h=parse_header(std::string_view(buffer).substr(cursor,12));
        const size_t length=16+h.body_len();
        ensure(length); // May refill. Take views only after the last refill.
        const auto body=std::string_view(buffer).substr(cursor+12,length-12);
        verify_body(h,body);
        const auto key=body.substr(0,h.key_len);
        if (!hashes.empty() && std::string_view(table->last_key)>=key)
            throw std::runtime_error("invalid sorted table order");
        if (table->blocks.empty() || table->blocks.back().bytes+length>block_target)
            table->blocks.push_back({string(key),p,0,hashes.size()});
        auto& block=table->blocks.back();
        table->offsets.push_back(static_cast<uint16_t>(block.bytes));
        block.bytes+=length;
        hashes.push_back(BloomFilter::hash(key));
        table->last_key.assign(key.data(),key.size());
        cursor+=length;
        p+=static_cast<int64_t>(length);
    }
    table->index_heads();
    table->mapping.open(table->fd,table->file_bytes);
    table->offsets.shrink_to_fit();
    table->records=hashes.size();
    table->bloom=BloomFilter(hashes.size());
    table->tags.reserve(hashes.size());
    for (auto h:hashes) {
        table->bloom.add_hash(h);
        table->tags.push_back(static_cast<char>(h>>56));
    }
    return table;
}

// Each reader locks one stripe. A writer takes all stripes in index
// order. The stripe lock also protects counters when threads share a slot.
struct alignas(64) KVStore::ReadSlot {
    std::mutex mutex;
    uint64_t bloom_checks=0, bloom_negatives=0, block_reads=0;
    uint64_t cache_hits=0, cache_misses=0, point_decodes=0;

    void add_to(ReadStats& total) const {
        total.bloom_checks+=bloom_checks;
        total.bloom_negatives+=bloom_negatives;
        total.block_reads+=block_reads;
        total.cache_hits+=cache_hits;
        total.cache_misses+=cache_misses;
        total.point_decodes+=point_decodes;
    }
};

KVStore::ReadSlot& KVStore::reader_slot() {
    static std::atomic<size_t> next{0};
    static thread_local const size_t index=next.fetch_add(1,std::memory_order_relaxed)%slot_count;
    return counters[index];
}

KVStore::Exclusive KVStore::exclusive_lock() {
    std::lock_guard gate(admission);
    Exclusive locks;
    draining.store(true);
    try {
        for (size_t i=0;i<slot_count;++i)
            locks[i]=std::unique_lock<std::mutex>(counters[i].mutex);
    } catch (...) {
        draining.store(false);
        throw;
    }
    draining.store(false);
    return locks;
}

std::unique_lock<std::mutex> KVStore::read_lock(ReadSlot& slot) {
    if (draining.load()) {
        std::lock_guard gate(admission);
    }
    return std::unique_lock<std::mutex>(slot.mutex);
}

std::shared_ptr<const KVLoadedBlock> KVStore::load_block(const Table& table,size_t i,ReadSlot* point) {
    const auto& block=table.blocks.at(i);
    const size_t stripe=i+table.id;
    if (point) {
        if (auto hit=cache->get(block.cached,stripe)) {
            ++point->cache_hits;
            return hit;
        }
        ++point->cache_misses;
    }
    auto bytes=std::make_shared<const KVLoadedBlock>(table.mapping.data()
        ? string(table.mapping.data()+block.offset,block.bytes)
        : table.read_block(block));
    if (bytes->size()!=block.bytes) throw std::underflow_error("incomplete SSTable block");
    if (point) {
        ++point->block_reads;
        cache->insert(block.cached,stripe,bytes);
    }
    return bytes;
}

KVStore::KVStore(string directory, size_t flush_bytes,size_t cache_bytes)
    : dir(directory), limit(flush_bytes),cache(std::make_unique<BlockCache>(cache_bytes)),
      counters(std::make_unique<ReadSlot[]>(slot_count)) {
    try {
        std::filesystem::create_directories(dir);
        lock_fd = files::acquire(dir+"/LOCK",files::Mode::lock);
        log_fd = files::acquire(dir+"/wal.log",files::Mode::log);
        files::sync_directory(dir);
        for (auto id:read_manifest(dir)) tables.push_back(open_table(id));
        auto end=files::end(log_fd);
        for (int64_t p=0; p<end;) {
            try {
                p=replay_one(log_fd,p,end,pending);
            } catch (const std::underflow_error&) {
                files::truncate(log_fd,p);
                files::sync(log_fd);
                break;
            }
        }
    } catch (...) { release(); throw; }
}

void KVStore::release() {
    cache->clear();
    tables.clear();
    for (int fd : {log_fd,lock_fd}) if (fd>=0) files::release(fd);
}
KVStore::~KVStore() { release(); }
void KVStore::check() {
    if (failed) throw std::runtime_error("I/O failure, reopen store");
}

// The submitting thread owns the request and operation storage until it
// observes completion under queue_mutex. Only the FIFO head performs I/O.
struct KVStore::Writer {
    const WriteBatch::Operation* ops;
    size_t count;
    string bytes;
    uint64_t payload=0;
    std::condition_variable ready;
    bool done=false;
    std::exception_ptr error;

    Writer(const WriteBatch::Operation* entries, size_t n) : ops(entries), count(n) {
        if (n>max_batch_ops) throw std::length_error("batch exceeds 65536 operations");
        size_t size=0;
        for (size_t i=0;i<n;++i) {
            const auto& [key,value]=ops[i];
            if (key.size()>max_field || (value && value->size()>max_field))
                throw std::length_error("field exceeds 16 MiB");
            size+=16+key.size()+(value ? value->size() : 0);
            if (size>max_batch_bytes) throw std::length_error("batch exceeds 64 MiB");
        }
        payload=size-16*n;
        if (n==1) {
            bytes=encode(ops[0].first,ops[0].second);
            return;
        }
        bytes=pack(batch_marker)+pack(static_cast<uint32_t>(size));
        bytes.reserve(size+16);
        bytes+=pack(checksum(bytes));
        for (size_t i=0;i<n;++i) bytes+=encode(ops[i].first,ops[i].second);
        bytes+=pack(checksum(std::string_view(bytes).substr(12)));
    }
};

void KVStore::put(const string& k,const string& v) {
    const WriteBatch::Operation op(k,v);
    submit(&op,1);
}
void KVStore::erase(const string& k) {
    const WriteBatch::Operation op(k,std::nullopt);
    submit(&op,1);
}
void KVStore::write(const WriteBatch& batch) {
    if (!batch.ops.empty()) submit(batch.ops.data(),batch.ops.size());
}

void KVStore::submit(const WriteBatch::Operation* ops,size_t count) {
    Writer self(ops,count); // Validate and serialize before joining the queue.
    std::unique_lock lock(queue_mutex);
    writers.push_back(&self);
#ifdef KVSTORE_TEST_FAILPOINTS
    if (test_waiters) writers.front()->ready.notify_one();
#endif
    self.ready.wait(lock,[&]{return self.done || writers.front()==&self;});
    if (!self.done) {
#ifdef KVSTORE_TEST_FAILPOINTS
        if (test_waiters) self.ready.wait_for(lock,std::chrono::seconds(3),
            [&]{return writers.size()>=test_waiters;});
#endif
        // Take a bounded FIFO prefix without delaying an uncontended writer.
        // Copy pointers, never queue iterators, across the unlocked interval.
        std::array<Writer*,group_requests> group;
        size_t n=0,total=0;
        for (Writer* w:writers) {
            if (n==group.size() || (n && total+w->bytes.size()>group_bytes)) break;
            group[n++]=w;
            total+=w->bytes.size();
        }
        lock.unlock();
        std::exception_ptr error;
        try { commit_group(group.data(),n); }
        catch (...) { error=std::current_exception(); }
        lock.lock();
        for (size_t i=0;i<n;++i) {
            writers.pop_front();
            group[i]->error=error;
            group[i]->done=true;
            if (i) group[i]->ready.notify_one();
        }
        if (!writers.empty()) writers.front()->ready.notify_one();
    }
    if (self.error) std::rethrow_exception(self.error);
}

void KVStore::commit_group(Writer* const* group,size_t count) {
    std::lock_guard serial(mutation);
    check();
    // Keep the stripes held through the failure handler if applying a group
    // throws. A reader must never see partially updated memory.
    Exclusive guard;
    try {
        files::end(log_fd);
        for (size_t i=0;i<count;++i) append(log_fd,group[i]->bytes);
#ifdef KVSTORE_TEST_FAILPOINTS
        if (kv_test_before_sync) kv_test_before_sync();
        if (crash_point && std::string_view(crash_point)=="sync_error")
            throw std::runtime_error("injected WAL sync failure");
#endif
        files::sync(log_fd);
        crash_after("wal_synced");
        // Readers use only the last published state during the WAL I/O.
        // Drain them before changing the visible data or statistics.
        guard=exclusive_lock();
        ++writes.wal_syncs;
        writes.write_requests+=count;
        writes.max_group_requests=std::max<uint64_t>(writes.max_group_requests,count);
        for (size_t i=0;i<count;++i) {
            const auto& w=*group[i];
            writes.wal_bytes+=w.bytes.size();
            writes.payload_bytes+=w.payload;
            writes.operations+=w.count;
            for (size_t j=0;j<w.count;++j)
                pending[w.ops[j].first]=w.ops[j].second;
        }
        if (size_t(files::end(log_fd))>=limit) flush_pending();
    } catch (...) { failed=true; throw; }
}

Value KVStore::get(const string& k) {
    auto& reads=reader_slot();
    auto guard=read_lock(reads);
    check();
#ifdef KVSTORE_TEST_FAILPOINTS
    if (kv_test_read_hook) kv_test_read_hook();
#endif
    if (auto it=pending.find(k); it!=pending.end()) return it->second;
    const auto hash=BloomFilter::hash(k);
    for (auto table=tables.rbegin();table!=tables.rend();++table) {
        const auto& t=**table;
        if (t.blocks.empty() || k<t.blocks.front().first || k>t.last_key) continue;
        ++reads.bloom_checks;
        if (!t.bloom.might_contain_hash(hash)) {
            ++reads.bloom_negatives;
            continue;
        }
        const auto i=t.point_block(k);
        const auto first=t.blocks[i].begin;
        const auto last=i+1<t.blocks.size() ? t.blocks[i+1].begin : t.records;
        const auto tags=std::string_view(t.tags).substr(first,last-first);
        const auto tag=static_cast<char>(hash>>56);
        auto at=tags.find(tag);
        if (at==std::string_view::npos) continue;
        const auto bytes=load_block(t,i,&reads);
        // A tag only narrows the candidates. Check every header and full
        // key. Verify each body on first use in this immutable block copy.
        do {
            ++reads.point_decodes;
            // Keep the key and nonmatching values as views into the pinned block.
            const auto record=std::string_view(bytes->data).substr(t.offsets[first+at]);
            const auto h=parse_header(record.substr(0,12));
            const auto body=record.substr(12,h.body_len()+4);
            bytes->verify_record(at,[&]{ verify_body(h,body); });
            const int order=body.substr(0,h.key_len).compare(k);
            if (!order) {
                if (h.value_len==UINT32_MAX) return {};
                return Value(std::in_place,body.data()+h.key_len,h.value_len);
            }
            if (order>0) break;
            at=tags.find(tag,at+1);
        } while (at!=std::string_view::npos);
    }
    return {};
}

ReadStats KVStore::stats() {
    auto guard=exclusive_lock();
    check();
    ReadStats result;
    for (size_t i=0;i<slot_count;++i) counters[i].add_to(result);
    result.runs=tables.size();
    for (const auto& t:tables) {
        result.records+=t->records;
        if (t->mapping.data()) result.mapped_bytes+=t->file_bytes;
        result.index_entries+=t->blocks.size();
        result.bloom_bytes+=t->bloom.bytes();
        result.lookup_index_bytes+=t->tags.capacity()+t->offsets.capacity()*sizeof(uint16_t)
            +t->blocks.capacity()*(sizeof(size_t)+sizeof(BlockCache::Slot))+t->heads.capacity()*sizeof(uint64_t);
    }
    result.cache_bytes=cache->bytes();
    result.cache_evictions=cache->evictions();
    return result;
}

WriteStats KVStore::write_stats() {
    auto guard=read_lock(reader_slot());
    check();
    auto result=writes;
    for (const auto& table:tables) result.active_sstable_bytes+=table->file_bytes;
    return result;
}

MemTable KVStore::merged(const string& prefix) {
    MemTable result;
    // Scans and full compaction bypass the point-lookup cache to avoid eviction.
    for (const auto& table:tables) {
        bool done=false;
        for (size_t i=table->block_for(prefix);i<table->blocks.size() && !done;++i) {
            auto bytes=load_block(*table,i,nullptr);
            for (size_t pos=0;pos<bytes->size();) {
                auto r=decode_block(bytes->data,pos);
                pos=static_cast<size_t>(r.next);
                if (r.key<prefix) continue;
                if (r.key.compare(0,prefix.size(),prefix)!=0) {
                    done=true;
                    break;
                }
                result[std::move(r.key)]=std::move(r.value);
            }
        }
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
    auto guard=read_lock(reader_slot());
    check();
#ifdef KVSTORE_TEST_FAILPOINTS
    if (kv_test_read_hook) kv_test_read_hook();
#endif
    return merged(prefix);
}

void KVStore::compact() {
    std::lock_guard serial(mutation);
    auto guard=exclusive_lock();
    check();
    if (tables.empty() && pending.empty()) return;
    publish(0);
}

void KVStore::flush() {
    std::lock_guard serial(mutation);
    auto guard=exclusive_lock();
    check();
    flush_pending();
}

void KVStore::flush_pending() {
    if (pending.empty()) return;
    size_t first=tables.size();
    if (first>=max_runs) {
        // Merge at least the two newest runs. Include an older run only when
        // its size is no larger than the accumulated newer data. This keeps
        // a large compacted base out of routine small-update compactions.
        first-=2;
        auto bytes=static_cast<uint64_t>(files::end(log_fd));
        for (size_t i=first;i<tables.size();++i)
            bytes=saturating_add(bytes,tables[i]->file_bytes);
        while (first>0 && tables[first-1]->file_bytes<=bytes) {
            --first;
            bytes=saturating_add(bytes,tables[first]->file_bytes);
        }
    }
    publish(first);
}

uint64_t KVStore::stream_merge(int fd,size_t first) {
    // Each source is sorted. At most one block and one current record per
    // disk run are retained; the mutable MemTable is already in memory.
    struct Cursor {
        const Table* table=nullptr;
        size_t block=0,pos=0;
        std::shared_ptr<const KVLoadedBlock> bytes;
        std::optional<Record> record;
    };
    std::vector<Cursor> sources(tables.size()-first+1);
    for (size_t i=0;i+1<sources.size();++i)
        sources[i].table=tables[first+i].get();
    auto mem=pending.begin();
    auto advance=[&](size_t i) {
        auto& c=sources[i];
        c.record.reset();
        if (!c.table) {
            if (mem==pending.end()) return;
            c.record=Record{mem->first,mem->second,0};
            ++mem;
            return;
        }
        if (!c.bytes || c.pos==c.bytes->size()) {
            c.bytes.reset();
            if (c.block==c.table->blocks.size()) return;
            c.bytes=load_block(*c.table,c.block++,nullptr);
            c.pos=0;
        }
        c.record=decode_block(c.bytes->data,c.pos);
        c.pos=static_cast<size_t>(c.record->next);
    };
    // Min-heap by key. For identical keys, the newest source wins.
    auto later=[&](size_t a,size_t b) {
        const auto& x=sources[a].record->key;
        const auto& y=sources[b].record->key;
        if (x!=y) return x>y;
        return a<b;
    };
    std::priority_queue<size_t,std::vector<size_t>,decltype(later)> heap(later);
    auto refill=[&](size_t i) {
        advance(i);
        if (sources[i].record) heap.push(i);
    };
    for (size_t i=0;i<sources.size();++i) refill(i);
    uint64_t total=0;
    while (!heap.empty()) {
        size_t i=heap.top();
        heap.pop();
        auto winner=std::move(*sources[i].record);
        refill(i);
        while (!heap.empty() && sources[heap.top()].record->key==winner.key) {
            i=heap.top();
            heap.pop();
            refill(i); // Skip older versions of the same key.
        }
        // Older unmerged runs may contain a deleted key.
        if (winner.value || first>0) {
            auto bytes=encode(winner.key,winner.value);
            append(fd,bytes);
            total+=bytes.size();
        }
    }
    return total;
}

void KVStore::publish(size_t first) {
    try {
        if (!tables.empty() && tables.back()->id==UINT32_MAX)
            throw std::overflow_error("SSTable generation exhausted");
        uint32_t id=tables.empty() ? 1 : tables.back()->id+1;
        uint64_t output_bytes=0;
        atomic_write(dir,run_name(id),[&](int fd){
            output_bytes=stream_merge(fd,first);
        });
        crash_after("run_published");
        auto next=open_table(id);

        std::vector<uint32_t> ids;
        for (size_t i=0;i<first;++i) ids.push_back(tables[i]->id);
        ids.push_back(id);

        // Publication is the commit point. Unlisted runs are never read.
        write_manifest(dir,ids);
        crash_after("manifest_published");
        // A crash before this reset is safe: WAL replay is idempotent.
        files::truncate(log_fd,0);
        files::sync(log_fd);
        crash_after("wal_reset");
        size_t merged_count=tables.size()-first;
        if (merged_count) {
            cache->clear();
            // Close old handles before deleting obsolete files (Windows).
            for (size_t i=first;i<tables.size();++i) {
                auto name=run_name(tables[i]->id);
                tables[i].reset();
                std::error_code ignored;
                std::filesystem::remove(dir+"/"+name,ignored);
            }
            tables.resize(first);
        }
        tables.push_back(std::move(next));
        pending.clear();
        writes.sstable_bytes+=output_bytes;
        writes.manifest_bytes+=12+4*ids.size();
        if (merged_count) {
            ++writes.compactions;
            writes.merged_runs+=merged_count;
        } else ++writes.flushes;
    } catch (...) {
        failed=true;
        throw;
    }
}
