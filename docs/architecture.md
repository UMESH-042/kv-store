# Engine architecture

KV-Store is an embedded, local C++17 database. Each database directory belongs to one process at a time; threads use a shared KVStore instance. The architecture follows the log-structured merge-tree approach.

## Components

```mermaid
flowchart TD
    API[KVStore API] -->|PUT and DELETE| WAL[Write-ahead log]
    WAL -->|Sync then apply| M[Ordered MemTable]
    M -->|Flush| W[Streaming SSTable writer]
    W --> S[Immutable sorted runs]
    W -->|Publish| MF[Manifest]
    MF -->|Success| R[Reset WAL]
    API -->|GET| L[Lookup]
    L --> M
    L -->|On miss| FI[Range and Bloom checks]
    FI --> SI[Sparse block index]
    SI --> TI[Candidate record tags]
    TI --> C[LRU block cache]
    C -->|Miss| S
    S -->|Selected runs| K[K-way compaction]
    M --> K
    K --> W
```

| File | Responsibility |
|---|---|
| `include/kv_store.h` | Public API, metrics and engine ownership |
| `include/memtable.h` | Ordered key/value map and tombstone representation |
| `src/kv_store.cpp` | Record format, WAL, manifest, lookups, flush and compaction |
| `src/table_mapping.h` | Read-only SSTable mapping with ordinary file reads as fallback |
| `src/files.h` | POSIX and Windows file operations, synchronization and locking |
| `include/bloom_filter.h` | Bloom filter with stable key hashing |
| `src/block_cache.h` | Shared byte budget with a per-block slot and sharded LRU lists |
| `src/main.cpp` | CLI and read-path demonstration |
| `src/benchmark.cpp` | Deterministic workload and metric reporting |
| `tests/test.cpp` | Regression tests, including child-process crash injection |

## Walk through a write

1. Serialize the key and value into a checksummed record. A null optional value encodes a deletion; an empty string is a live value.
2. Queue the encoded request. The FIFO leader takes the mutation mutex and appends a bounded group. It synchronizes the WAL once while readers can still see the prior state. See [write batches](write-batches.md).
3. Take all reader locks and apply the operations in order to the MemTable. Check the flush threshold after the complete group.
4. Write a sorted run to a temporary file. Sync and close it, then publish the run.
5. Write, sync and replace the manifest. The manifest lists active runs by ascending generation.
6. Truncate and synchronize the WAL. Close handles for replaced runs before attempting cleanup.

A completed operation is recoverable after a process exits at the tested boundaries. If an I/O operation fails, the store is marked failed where publication or mutation may have partially completed. Reopen to reconstruct state. External file modification and concurrent access outside the store lock are unsupported.

## Lookup and tombstones

GET checks the MemTable first. It examines sorted runs in reverse generation order, skips ranges outside the key, and checks each Bloom filter. A negative Bloom result avoids an index lookup and block load. A positive result triggers a binary search over the first keys of the blocks, accelerated by packed prefixes. Within the chosen block, matching one-byte tags yield offsets to candidate records. The engine checks each header and compares full keys. It remembers successful body checksums per record in an immutable block copy. Loading a new copy resets verification. Each live table block owns its cache slot.

If a matching record is a deletion tombstone, the result is missing immediately. Returning an older value would resurrect a deleted key. Prefix scans merge matching records by generation and remove tombstones after incorporating the MemTable.

### Index and cache budgets

The Bloom filter uses about ten bits per physical record, including tombstones. All seven probes use the same group of up to 512 bits. Packed eight-byte prefixes accelerate the sparse index search. Full keys resolve ties. Each record adds a one-byte tag and a two-byte offset within its block.

The default cache shares a 1 MiB payload budget and a 4,096-entry cap across 16 independently locked LRU lists. Hits refresh recency within a shard. One block can use the full byte budget. Scans and compaction bypass the point cache, and replacing existing runs clears it. The configured cache budget excludes the indexes, Bloom filters and OS page cache.

## On-disk format

All integers in the record and manifest formats are little-endian.

| Record field | Bytes |
|---|---:|
| Key length | 4 |
| Value length (0xffffffff for a tombstone) | 4 |
| FNV-1a header checksum | 4 |
| Key and optional value | Variable |
| FNV-1a payload checksum | 4 |

Single writes and SSTables share the record format above. A multi-operation WAL frame has a reserved key length of `0xffffffff`, a 32-bit body length, a checksum over those eight bytes, concatenated standard records and a checksum over the body. It uses the same byte order and checksums as ordinary records. Recovery drops an incomplete final frame as a unit. A complete frame with an invalid inner record or checksum fails opening. See [downgrade instructions](write-batches.md#compatibility) before using older binaries.

Keys and values may contain binary bytes and may each be up to 16 MiB. SSTables are strictly sorted with unique keys per run. Logical 4 KiB blocks are computed from record boundaries while opening a run. Large records occupy their own block. The engine reads 256 KiB windows during reconstruction, rereading a boundary record from its start and allowing larger windows for oversized records. It validates order and checksums while rebuilding the sparse index, record offsets, hash tags and Bloom filter. The cache starts empty. Existing files require no migration.

A table may hold a read-only file mapping. A cache miss copies a complete block from the mapping or uses the checked file-read fallback. The cache owns its copies and enforces the same byte limit. Mapping length is virtual address space. Resident pages depend on the OS. Never truncate or replace a live table externally. A fault on a mapped page can terminate the process, for example following a storage I/O failure. Define KVSTORE_NO_MMAP at compile time to use the checked read path exclusively.

The manifest has magic KV01, a 32-bit count, ascending 32-bit run IDs, and an FNV-1a checksum. ID zero identifies a legacy single sorted table. New runs use generation IDs greater than the latest active generation. Missing referenced files, invalid ordering, and checksum errors fail opening rather than silently using damaged data.

A legacy database with only `sorted.sst` can be read without a manifest. The next successful flush of pending changes or full compaction publishes a manifest. An incomplete trailing WAL record is truncated during replay. Checksum failures cause an error.

## Streaming compaction

The engine merges a contiguous newest suffix of runs and the pending MemTable. A minimum heap orders current records by key and breaks ties in favor of the newer source. Each source advances record by record. The winner is written directly to the output; older versions are discarded. When older runs remain active, tombstones must remain in the output.

The default limit is eight active sorted runs. At the limit, the engine merges at least two newest runs and includes progressively older runs when their size fits the accumulated newer data. This avoids repeatedly rewriting a large base during small updates. Explicit compact merges all runs.

For N records and R selected disk runs, the heap merge performs O(N log(R+1)) ordering work. It retains one logical block and current record per disk cursor, plus the MemTable and current output record. Opening the resulting run additionally uses a temporary hash vector and reconstructs metadata. The policy uses run size and age; there are no level-specific key ranges.

## Process crash matrix

The test executable injects abrupt process exits after the WAL sync and at three publication boundaries. The production CLI and benchmark have the controls compiled out.

| Exit point | Manifest | WAL | Recovery behavior |
|---|---|---|---|
| Batch synced before MemTable update | Previous runs | Complete batch | Replay the complete batch |
| New SSTable published | Previous runs | Intact | Ignore unlisted run and replay log |
| New manifest published | New active runs | Intact | Replay absolute puts/deletes idempotently |
| WAL reset, before old-file cleanup | New active runs | Empty | Read from published runs |

The test process exits immediately without C++ stack unwinding and the parent opens the database again. Tests also simulate a truncated trailing WAL record, stale WAL replay after a partial compaction, and corrupt records and manifests.

## Trade-offs and known limits

- A single process owns the database directory through an OS-level lock. Point reads and scans [share the engine lock](concurrent-reads.md). Writers queue under a separate mutex. Write publication, flushes, compaction and read statistics snapshots take every reader lock.
- WAL synchronization favors process-crash durability over write throughput. Concurrent writers can share a sync. A group can temporarily exceed the flush threshold.
- File replacement and directory synchronization are separate concerns. Linux synchronizes the database directory after publication. Windows uses write-through replacement and has no portable directory fsync in this implementation. Power-loss behavior has not been established.
- The manifest is authoritative, so unlisted files after an interrupted publication or failed cleanup are ignored. They can consume storage. External removal of the manifest or complete records cannot always be detected by checksums. Keep backups and never modify a live database directory.
- All sparse indexes and filters are rebuilt by scanning SSTables on open. Persisted metadata would improve startup cost. The block cache has a payload budget and entry cap; the indexes and result of a full scan are separate allocations.
- Benchmarks measure engine-level operations, logical block loads and encoded bytes. Actual device I/O depends on the OS, cache, filesystem and hardware.
- The project has no SQL layer, transactions, replication, snapshots, background compaction or production availability guarantees. These make useful extensions after the current embedded-storage scope.
