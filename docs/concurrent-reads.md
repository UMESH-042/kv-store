# Concurrent reads

Share one KVStore instance between threads. Stop and join the threads before
destroying the store. Rebuild C++ clients with the new library because the
private object layout changed. The public calls and disk format are unchanged.

| Operation | Engine lock | What this means |
|---|---|---|
| `get()`, `scan()`, `write_stats()` | Shared | Readers can overlap and keep the current MemTable and files stable. |
| Write group, flush, compaction | Exclusive | The whole group becomes visible together. Disk synchronization can delay new reads. |
| `stats()` | Exclusive | One consistent snapshot of cache occupancy, counters and active runs. |

A single scan sees both keys of a [batch](write-batches.md) together.
Separate gets can straddle a commit. There is no snapshot spanning calls.
Long scans delay commits and concurrent scans allocate separate result maps.
When an exclusive caller starts waiting for the engine lock, it closes an
admission gate to incoming readers. Readers already past the gate may enter.
Scheduling and wait times still depend on the operating system.

## Shared state on the read path

- A hash of the generation and block offset selects a cache shard. Each shard
  protects its own index and LRU list. Readers hold shared ownership of the
  returned immutable bytes through decoding, even if another thread evicts them.
  Two misses can load the same block independently. Only one copy is charged
  to the cache. Loading and decoding happen outside the shard lock.
- The payload budget and 4,096 entries are split across 1 to 32 shards.
  Below 64 KiB there is one LRU. At the default 1 MiB, each of 32 shards
  holds up to 32 KiB and 128 entries. A block larger than its share bypasses
  the cache. A busy shard can evict entries while others have space.
  Indexes, in-flight buffers and evicted blocks still held by readers cost
  additional memory. Scans and compaction bypass the cache.
- Threads distribute read counters across 32 aligned slots. Atomic increments
  preserve counts even when multiple threads use the same slot.
- If mapping fails, POSIX reads use explicit offsets. Windows protects the
  entire seek and read loop with one mutex per table. Fallback reads from the
  same table can therefore serialize on Windows.

## Reproduce the comparison

From the patched repository with Python, Git and g++ on PATH, run

~~~sh
python tools/compare_reads.py --base 6d8dedf --reads 262144 --trials 5
~~~

The script exports only the baseline source and headers into a fresh build
directory. It compiles the same driver twice with C++17, -O2, -DNDEBUG and
-pthread. Run order reverses on alternating trials. Each process creates one
SSTable with 2,048 keys and 128-byte values, reopens it, then warms the
1 MiB cache by verifying every key.

Workers divide a fixed trace of 262,144 uniform successful lookups generated
by MT19937 with seed 42. Throughput includes timing and answer checking from
worker release to the final worker finishing. Latency measures individual
`get()` calls. Setup, thread creation and sorting are outside the timer.
The script checks values and cache counters and writes a CSV under `build/`.

## Linux sample

These are medians of five trials on a shared Linux environment with GCC 14.2.
Each speedup compares the same number of workers. The latency columns show
the median of the five per-run p99 values.

| Readers | Before, reads/s | After, reads/s | Speedup | Before p99, µs | After p99, µs |
|---:|---:|---:|---:|---:|---:|
| 1 | 1,681,418 | 1,637,617 | 0.97× | 0.651 | 0.701 |
| 2 | 686,730 | 3,167,255 | 4.61× | 40.660 | 0.731 |
| 4 | 859,632 | 3,700,908 | 4.31× | 44.716 | 0.842 |
| 8 | 739,549 | 2,665,914 | 3.60× | 143.931 | 0.962 |

The single-reader median fell 2.6%. Four readers delivered the highest
throughput in this sample. All measured lookups hit the cache. These results
do not predict performance for disk misses, mixed writes, scans, HTTP clients
or other machines. Sub-microsecond timings are sensitive to clock resolution
and scheduling.

[All 40 runs](concurrent-reads-linux.csv) use a local reconstruction of the
post-group-commit baseline. The CSV records the local commit ID. To compare
the actual source trees, run `git rev-parse 6d8dedf:include 6d8dedf:src`.
The measured trees were `c2d0be94ed32363194aeb75781d9a64423cfdfbf` and
`51114854ae1c49917eddbdf7ab78cb77568b212c` respectively.

## Regression tests

The test build pauses a get and a scan just inside the lock. Both must enter
before either leaves. Other tests check counter totals with up to 36 workers,
eviction, tombstones, paired updates during scans, flush, compaction and reopen.
Configure CMake with `-DKVSTORE_TEST_NO_MMAP=ON` to force file reads in
the engine test executable. CI uses this option on Windows and Linux.
The native build scripts retain normal mapping behavior.

## Windows sample

[All 40 Windows runs](concurrent-reads-windows.csv) compare the working tree
with `6d8dedf` on Windows 11 using MSYS2 GCC 16.2.0. Each row gives medians
from five runs per engine with 262,144 reads per run. Every timed read hit
the cache. Latency columns are in microseconds. The separate MSVC 2019 x64
build passed the engine suite and the benchmark and attendance smoke tests.

| Readers | Before reads/s | After reads/s | Speedup | Before p50 | After p50 | Before p99 | After p99 |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 1,487,541 | 1,319,631 | 0.89x | 0.500 | 0.600 | 1.500 | 1.800 |
| 2 | 781,578 | 1,770,479 | 2.27x | 0.600 | 0.800 | 32.800 | 3.300 |
| 4 | 649,061 | 1,030,678 | 1.59x | 0.800 | 2.000 | 146.900 | 25.600 |
| 8 | 691,361 | 926,206 | 1.34x | 0.700 | 3.800 | 314.700 | 49.200 |

Two readers gave the highest throughput on this machine. They achieved 2.27x
the old two-reader rate and 34.2% more throughput than one reader on the new
engine. With four or eight readers, throughput still exceeded the old engine
at equal concurrency but fell below the new engine's single-reader rate.

The trade-off shows up in latency. At four readers, p99 fell 82.6% while p50
rose from 0.8 to 2.0 microseconds. At one reader, throughput fell 11.3% and
p99 rose from 1.5 to 1.8 microseconds. This small, warm workload does not
isolate the cause of the slowdown or predict behavior under concurrent writes.
