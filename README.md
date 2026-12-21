# kv-store

An embedded C++17 key-value storage engine built around an LSM-tree design, for native Windows and Linux. It uses one mutable ordered map and multiple immutable sorted runs. The engine has no external database dependencies.

- Synchronous write-ahead log, checksummed binary records, manifest-based process-crash recovery and tombstones.
- Immutable SSTables, sparse block indexes, Bloom filters and a bounded LRU block cache.
- Streaming k-way compaction with a size-aware selection policy.
- Automated regression tests on Windows and Linux, with reproducible latency, throughput and write-amplification benchmarks.

[Architecture and design trade-offs](docs/architecture.md) · [Measured benchmark results](docs/benchmark-results.md) · [CI workflow](.github/workflows/test.yml)

In a recorded Windows workload of 10,000 point lookups, the LRU cache reduced engine block loads from 7,577 to 34 and measured throughput increased from 244,248 to 402,123 lookups/s. These observations are from one deterministic read trace after 2,000 inserts and 500 updates. See the benchmark report for latency, methodology and limitations.

[Attendance benchmark and design exercise](docs/attendance.md) covers 1 million and 10 million synthetic records, session scans, duplicate check-ins, restart time and synchronous log costs. It includes native PowerShell instructions and raw Linux results.

[Indexed reads and benchmark results](docs/indexed-reads.md) compares the original and optimized engine using identical attendance records and an accelerated LevelDB build. The optional comparison workflow can also target RocksDB. Neither external library is required for the regular CLI or tests.

[Windows comparison with LevelDB 1.23](docs/windows-indexed-reads.md) reports 586,035 random successful lookups/s for indexed KV-Store and 357,886/s for LevelDB on one million synthetic attendance records. The report includes individual trials, latency, startup costs and memory trade-offs for this single-threaded workload.

## Windows 11 and VS Code

Clone the repository or extract the ZIP to a fresh directory on D: and open the folder containing build.cmd in VS Code. Use a local NTFS directory and a simple ASCII path. Install the Microsoft C/C++ extension. The script detects MSVC Build Tools or a recent thread-enabled MinGW-w64 g++ on PATH. If neither is present, install the Desktop development with C++ workload including the Windows SDK in Visual Studio Build Tools.

Press Ctrl+Shift+B or run these commands in PowerShell.

```powershell
.\build.cmd
.\build\kv.exe data put user:1 Umesh
.\build\kv.exe data compact
.\build\kv.exe data get user:1
.\build\kv.exe data scan user:
```

Look for All checks passed and then Umesh. Edit src/main.cpp for commands, src/kv_store.cpp for storage behavior and tests/test.cpp for regression tests. Rebuild after saving. Running a single source file omits the rest of the engine.

Windows uses exclusive lock-file access, binary file descriptors, _commit and MoveFileEx with replacement and write-through. The directory sync below applies to Linux. Windows has no equivalent directory sync in this implementation. Test on a disposable directory first.

## Linux demo

Use a Linux filesystem such as your WSL home directory. Install g++ and make, then run from the repository root.

```bash
make
make test
./build/kv data put user:1 Umesh
./build/kv data put user:2 Rahul
./build/kv data compact
./build/kv data del user:2
./build/kv data scan user:
./build/kv data get user:1
```

The scan prints only user:1 and Umesh. Each command reopens the database. A missing get exits with 1 and errors exit with 2. Use the C++ API in include/kv_store.h for binary strings. Each key and value can occupy up to 16 MiB.

## Trace a write through the engine

1. **Write-ahead log** — update appends a record and calls fsync before changing the MemTable. A completed write can be replayed after an abrupt exit. An interrupted operation can also appear after recovery.
2. **MemTable** — std::map owns the keys so temporary input buffers can disappear. A deletion stores a tombstone. Without it, a lookup could return an older value from disk.
3. **Disk lookup** — get checks the map first. On a miss it searches runs from newest to oldest using a key-range check, Bloom filter and sparse block index. A cache miss reads one logical block. A tombstone stops the lookup. scan merges matching prefixes, giving newer entries priority.
4. **Flush** — at 1 MiB of WAL bytes by default, or on demand with the flush command, write just the MemTable as a new sorted run (SSTable). Keep tombstones because older runs may still contain the deleted value. The manifest lists active runs from oldest to newest.
5. **Compaction** — at eight existing runs, the next flush triggers a size-aware streaming merge of newer runs. The oldest large run can remain untouched. The compact command merges all runs. A full merge can drop tombstones; a partial merge must retain them.
6. **Recovery** — opening loads the manifest, rebuilds each run index and Bloom filter and replays the WAL in order. If a crash leaves the old WAL after manifest publication, replaying its absolute puts and deletes is idempotent.

The WAL and SSTables use little-endian 32-bit key length, value length (all ones means deletion), FNV-1a header checksum, key and value bytes, then a 32-bit FNV-1a payload checksum. Recovery truncates incomplete trailing log records and rejects checksum mismatches. Checksums cannot detect the removal of whole records or the loss of the manifest itself. Missing manifest-listed runs and a corrupt manifest are rejected. Keep backups.

## Try multiple SSTables on Windows

```powershell
$db = "build\demo-runs"
.\build\kv.exe $db put key old
.\build\kv.exe $db flush
.\build\kv.exe $db put key new
.\build\kv.exe $db flush
.\build\kv.exe $db get key
Get-ChildItem $db
.\build\kv.exe $db del key
.\build\kv.exe $db flush
.\build\kv.exe $db scan
.\build\kv.exe $db compact
Get-ChildItem $db
```

Start with a fresh directory. Two flushes create two runs (sst-1.sst and sst-2.sst); the lookup returns new. Deleting and flushing produces a tombstone in a newer run. Full compaction replaces the runs with one empty run because the deleted key has no live value.

## Publication and recovery ordering

The binary MANIFEST format is KV01, a little-endian uint32 count, that many uint32 run IDs in increasing order, then a uint32 FNV-1a checksum over the preceding bytes. ID zero identifies the legacy sorted.sst file. Old stores without a manifest can be opened and upgraded on the first successful flush or compaction.

1. Write the new run to a temporary file, sync it, close it and rename it into place. Sync the directory on Linux.
2. Write and sync a new manifest to a temporary file. Close it and replace the previous manifest. Sync the directory on Linux.
3. Reset and sync the WAL only after the manifest has been published.
4. For compaction, close the replaced run handles and attempt to remove their files. Unmerged runs remain in the manifest.

The manifest is authoritative. An unlisted run can be left behind if a process exits mid-publication or cleanup fails. Readers ignore it. A later publication may reuse an unlisted generation. Windows uses write-through file replacement, but lacks directory fsync in this implementation. The process-crash tests do not prove power-loss safety.

## Read-path optimizations

- Each run has a **Bloom filter** with approximately ten bits per physical record. All seven probes stay within one 512-bit group or a smaller filter for tiny runs. Tombstones participate so a deletion can hide an older value.
- The **sparse block index** stores each block’s first key and byte range. Packed key prefixes narrow the binary search for point lookups. Equal prefixes require full-key comparisons.
- The **record index** stores a one-byte hash tag and two-byte offset for each physical record in memory. Only matching tags trigger record decoding. The engine checks the complete key and checksums before accepting a match. A large record occupies a block by itself at offset zero.
- **LRU block cache:** point lookups share a cache of up to 1 MiB of block payload (configurable in the C++ API) and 4,096 entries. A hit moves the entry to the front of the list. Eviction removes the least recently used entry. Large blocks that exceed the budget bypass the cache. Scans and compaction bypass the cache, and any compaction clears it.
- **Counters:** the probe command performs several point lookups in the same process, then reports their Bloom and cache activity.

```powershell
$db = "build\read-demo"
.\build\kv.exe $db put alpha one
.\build\kv.exe $db put omega two
.\build\kv.exe $db flush
.\build\kv.exe $db probe alpha alpha omega middle
```

The first two keys share a block. Repeated reads should show a cache hit. The missing key middle is checked by the Bloom filter because it falls within the run's key range. A false positive is allowed, but a false negative would be a correctness bug. The block read count measures successful block reads by the point lookup path, not physical device I/O. Metadata reconstruction, scans, WAL replay and the operating system cache are outside these counters.

```mermaid
flowchart TD
    A[Point lookup] --> B{MemTable entry?}
    B -->|Yes| C[Return value or tombstone]
    B -->|No| D[Next newest SSTable]
    D --> E{Key range and Bloom match?}
    E -->|No| D
    E -->|Maybe| F[Binary search sparse index]
    F --> T{Matching key tag?}
    T -->|No| D
    T -->|Yes| G{Block cached?}
    G -->|No| H[Read and cache block]
    G -->|Yes| I[Check candidate records]
    H --> I
    I -->|Found| C
    I -->|Absent| D
    D -->|No runs left| J[Missing]
```

## Streaming and size-aware compaction

Each selected run contributes one cursor over its sorted records. The MemTable is the newest cursor. A min-heap of cursor IDs orders their current records by key, breaking ties in favor of the newest source. Emit the winning value and advance every source with that key. The output is written directly to a temporary SSTable. For R runs and N input records, the merge uses O(N log(R+1)) ordering work and retains one block and current record per disk run, plus the existing MemTable and one encoded output record.

When the eight-run limit is reached, the engine selects at least the two newest runs, then extends the selection backward only while the next older run is no larger than the accumulated newer bytes (including the current WAL). Selecting a contiguous newest suffix allows the replacement run to have the newest generation ID and preserves the manifest's lookup order. Retain deletion tombstones whenever older runs remain. Explicit compact streams every run and can discard tombstones. This size-aware policy uses run age and size, with no level-specific key ranges. Compaction is synchronous under the database mutex.

## Repeatable benchmark

The optimized benchmark executable is built alongside the CLI and tests. It creates a new database directory, rejects an existing path, and leaves the database available to inspect afterward.

Windows PowerShell:

```powershell
$db = "build\bench-" + (Get-Date -Format "yyyyMMddHHmmss")
.\build\bench.exe $db 2000 10000 128 | Tee-Object -FilePath .\build\benchmark-results.txt
```

Linux:

```bash
./build/bench "build/bench-$(date +%s)" 2000 10000 128
```

Arguments are fresh directory, initial record count, point-read count and value size in bytes. It uses seed 42, a 64 KiB flush threshold and synchronous WAL writes. Read tests use the same trace (75% hot existing keys, 25% missing keys), once with no engine cache and once with a 1 MiB cache. Updates are flushed every 32 operations. Every point lookup and every final key is checked against its expected value.

- Throughput is operations per second using phase wall time. Write-phase wall time includes explicit flushes.
- p50, p95 and p99 are individual operation latency percentiles in microseconds. Explicit flushes are outside individual latency measurements; automatic compaction can occur within a put.
- Engine write amplification for insert/update phases is (WAL record bytes + SSTable bytes + manifest bytes written) divided by user key/value payload bytes. Explicit compactions report their output bytes separately.
- Block reads count successful engine block loads. They do not measure physical storage-device reads. The database is reopened for each read phase, and startup is excluded from timing. The operating system page cache can remain warm across both runs. CPU cost, filesystem and workload affect elapsed performance. Run several repetitions before claiming a throughput gain.

CI executes a small correctness workload as a smoke test, not a performance threshold.

## Tests and limits

Run make test or build.cmd to exercise abrupt process exit, a partial log write, stale log replay, corruption, exclusive open, binary keys, four concurrent writers and 1,000 seeded operations compared against an ordered map. Regression tests also cover multiple run publication, tombstones, orphaned runs, automatic compaction, legacy store migration, corrupt manifests, Bloom negatives, sparse-index boundaries, LRU eviction, cache bypass, large values, streaming partial compaction, retained tombstones and stale WAL replay after a partial merge. The test binary also injects abrupt process exits after run publication, manifest publication, and WAL reset. The normal builds omit the test crash controls. These tests establish recovery at selected process-crash boundaries; power-loss behavior has not been established.

One process owns a database directory. Threads share one KVStore instance and operations serialize under a mutex. Use a dedicated trusted directory. A failed write may have reached disk. Reopen after an I/O error.

Block and record indexes and Bloom filters stay in memory. The record index adds roughly three bytes per entry plus block metadata. The engine attempts a read-only mapping for each immutable table. Compile with -DKVSTORE_NO_MMAP to force ordinary file reads. Startup reads every run to reconstruct the index and filter, using a temporary hash vector per run. The file format does not yet persist these structures. Full scans materialize their results in memory. Streaming compaction retains a block and current record per selected run, but the subsequent metadata rebuild still uses a temporary hash vector. Reads and writes serialize during compaction. This implementation is intended for local small-to-medium datasets; it has no background workers, persistent indexes, or level-specific key-range layout.
