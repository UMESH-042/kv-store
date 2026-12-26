# When does a faster lookup carry over?

A storage engine has no single speed. In this small Linux experiment, KV-Store led on repeated session reads. LevelDB led on larger, less predictable lookups. The inventory ranking changed between runs. Treat the results as clues about which workload to investigate.

[Measured trials](workloads-linux.csv) · [First exploratory run](workloads-linux-o3.csv) · [Driver](../tools/workloads.cpp) · [Shared reference adapter](../tools/reference_store.h)

## Four scenarios beyond attendance

Each phase uses its own database. Every key is an eight-character hexadecimal ID produced by a deterministic permutation. Payloads contain pseudorandom binary bytes.

| Profile | Starting data | Operations per trial | Question |
|---|---|---|---|
| Sessions | 8,192 × 128 B | 20,000 reads, 90% targeting 128 keys and 10% across all keys | What happens when a small set is repeatedly requested? |
| Catalog | 4,096 × 1 KiB | 20,000 lookups, 90% uniform hits and 10% guaranteed misses | How expensive are scattered reads of medium values? |
| Documents | 512 × 8 KiB | 10,000 uniform hits | What happens when each value exceeds the normal 4 KiB block target? |
| Inventory | 2,048 × 128 B | 1,000 operations, 70% reads, 20% puts and 10% deletes | How do synchronous mutations affect tail latency? |

These are synthetic access patterns. The session trace has no expiration, the document trace performs no parsing, and the inventory trace models individual key changes with one caller. It does not implement concurrent stock reservations.

## Inspect inventory latency

The driver keeps the summary on stdout. After reopen verification it also
writes `inventory-latency.csv` in the new workload directory. Each row gives
the one-based trial and operation, the kind (R read, W put, D delete) and KV
call time in microseconds. These are full call durations, including the sync
for a mutation. No extra clock calls are added to the measured loop.

Keep reads and mutations separate when calculating p99, p99.9 and maximum.
The combined p99 can miss nine slow writes in 1,000 calls. Pool the raw
samples for a given build and machine, retain per-pass results and count
writes taking at least 10 ms. That threshold is diagnostic. For a full
inventory trial the driver verifies exactly 300 operations recorded as
mutations, 300 write requests and 300 WAL syncs. Smoke mode expects 60 each.
Concurrent group commit has a separate test because writers can share a sync.
Historical engines without these counters still run the workload but skip the
counter assertions. The performance workflow retains both event files.

## Results with both builds using -O2

Median operations per second and median trial p99 latency in microseconds. Higher throughput and lower latency are preferable. The p99 for inventory combines reads and writes.

| Profile | KV-Store ops/s | LevelDB ops/s | KV-Store p99 µs | LevelDB p99 µs |
|---|---:|---:|---:|---:|
| Sessions | 2,174,568 | 765,361 | 1.30 | 1.77 |
| Catalog | 487,781 | 669,651 | 3.02 | 2.04 |
| Documents | 77,117 | 445,675 | 63.63 | 2.90 |
| Inventory | 5,380 | 5,839 | 1,093.17 | 936.39 |

The short runs are sensitive to background load. In the fourth catalog trial KV-Store recorded 297,887 ops/s and 24.30 µs p99, compared with roughly 488–502 thousand ops/s in the other three. All trials remain in the CSV.

The first exploratory run compiled the harness and KV-Store at -O3 with the same -O2 reference library. Median throughput in that run was 2,188,504 vs 703,429 for sessions, 528,907 vs 702,349 for the catalog, 83,980 vs 448,898 for documents and 5,784 vs 5,486 for inventory. The inventory rates overlap and both engines led in two of the four initial trials. The builds and timing conditions varied, so these runs cannot isolate the effect of a compiler flag.

## What these results suggest

- **Locality matters.** The sessions profile concentrates most reads in a small part of the key space. The full dataset and the hot subset place different demands on the cache.
- **The larger-value gap deserves profiling.** KV-Store copies a block on a cache miss and checks the candidate record's payload during decoding. Byte processing and copies are plausible contributors. To isolate them, hold keys, access pattern, cache size and build constant while sweeping value sizes. Measure cache misses, copied bytes and time spent validating before changing the engine.
- **Mixed workloads need more than a median.** A fast median read can coexist with millisecond synchronous writes. The inventory update volume fits below the write threshold. Long-running compactions, cold storage, concurrency, power failure and network round trips remain untested here.

## Method

Linux x86-64 VM, AMD EPYC 9V74, ext4 virtual disk, GCC 14.2.0 and C++17. The reference was the classic-level variant of LevelDB 1.20 with the accelerated SSE4.2 checksum object. This differs from the [Windows LevelDB 1.23 attendance experiment](windows-indexed-reads.md). Keep results from the two environments separate.

Each engine uses a 1 MiB block cache setting and 16 MiB buffer or log threshold. Compression is disabled, checksum verification enabled and writes synchronous. The cache limit excludes indexes and resident file pages. Each store is seeded through public writes, compacted, closed and reopened outside the timer. The OS page cache can remain warm. There is no artificial cache eviction between trials.

Both stores consume exactly the same generated operations and expected values. The four trials use seeds 42 through 45 and alternate which engine runs first. Inventory changes accumulate across trials. Every read is checked against an independent expected state. After a clean reopen, a full scan must match every live key and value, with no extra records. A nonzero exit invalidates the run. Throughput includes checking the answers. Individual latency samples time the API calls. Medians use the middle two trial values. One machine and four short trials provide exploratory evidence only.

## Try a quick comparison on Windows

Use the MSYS2 UCRT64 compiler and LevelDB package described in the [comparison guide](leveldb-comparison.md). From the repository root in PowerShell, run these commands. They build only the optional driver. No CMake installation is needed for this path.

```powershell
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++17 -O2 -DNDEBUG -pthread -Iinclude -DKV_WITH_LEVELDB tools\workloads.cpp src\kv_store.cpp -lleveldb -o build\workloads-leveldb.exe
if ($LASTEXITCODE -ne 0) { throw 'Compilation failed' }
$run = "build\scenarios-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\build\workloads-leveldb.exe $run --smoke | Tee-Object -FilePath "$run.csv"
if ($LASTEXITCODE -ne 0) { throw 'Verification failed' }
```

The smoke test uses 128 starting keys per profile and 200 operations per trial. Its rates only check that measurement works. For the workloads in the table, choose another fresh path and omit `--smoke`. The normal run seeds 14,848 records per engine. All data goes under the new directory. Save the CSV and note the environment.

## Linux

With CMake and a packaged LevelDB development library installed, use the following. A packaged LevelDB build can differ from the measured one.

```bash
cmake -S . -B build/paired -DKVSTORE_WITH_LEVELDB=ON -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG"
cmake --build build/paired --target workloads-leveldb
run="build/scenarios-$(date +%s)"
./build/paired/workloads-leveldb "$run" > "$run.csv"
```

For the historical variant, use [the classic-level build script](../tools/build-classic-level.sh) with the LevelDB 1.20 source directory and `sse42` on compatible hardware. Add `-DCMAKE_CXX_FLAGS=-DKV_CLASSIC_LEVEL`, `-DLEVELDB_INCLUDE_DIR=/absolute/path/to/leveldb-1.20/include` and `-DLEVELDB_LIBRARY=/absolute/path/to/libleveldb.a` from that build to the configure command. To measure only KV-Store, use the default [CMake build](building.md) and the `workloads` executable without external libraries.
