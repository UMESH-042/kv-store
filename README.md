# KV-Store

**[Open the interactive benchmark website ↗](https://umesh-042.github.io/kv-store/)** · [Linux results](docs/paired-linux.md) · [Quick start](#quick-start) · [How it works](#how-it-works)

KV-Store is an embedded C++17 database for Windows and Linux. It stores keys and values in a local directory. You can use it from C++, run the command-line tool, or try the [local HTTP API](docs/http-api.md).

An attendance system inspired this project. How can a check-in survive a restart and still be quick to look up? KV-Store explores that question with a log-structured merge tree (LSM tree) implemented from scratch.

| I want to… | Start here |
|---|---|
| Explore performance without installing anything | [Interactive Windows charts](https://umesh-042.github.io/kv-store/) · [Linux comparison](docs/paired-linux.md) |
| Try the database without a compiler | [Download a release](https://github.com/UMESH-042/kv-store/releases) · [Kit guide](docs/kit-guide.md) |
| Learn the architecture | [Trace a write through the engine](docs/engine-walkthrough.md) · [Attendance example](examples/attendance.cpp) |
| Integrate it into an application | [User guide](docs/user-guide.md) · [Node.js and PowerShell](docs/http-api.md) |

## Benchmarks

### [Explore the Windows benchmarks online ↗](https://umesh-042.github.io/kv-store/)

Choose **Embedded engine** to compare the original and indexed engines with LevelDB 1.23 on one million attendance records. Switch between throughput, median latency and p99 latency. Choose **HTTP API** to see what changes as more clients connect.

For offline use, [download benchmark.html](https://github.com/UMESH-042/kv-store/raw/refs/heads/main/docs/benchmark.html) and open the saved file in your browser. If you already cloned the repository, open `docs/benchmark.html`.

### Linux results

The newer Linux study is separate from the Windows charts. It compares KV-Store at `962428e` with the LevelDB 1.20 variant in classic-level 3.0.0. Each number below is the median of four single-caller trials.

| Synthetic workload | KV-Store ops/s | LevelDB ops/s | KV-Store wins |
|---|---:|---:|---:|
| Sessions, 8,192 keys, 128 B | 3,360,484 | 717,335 | 4/4 |
| Catalog, 1 KiB, 10% misses | 311,580 | 412,856 | 0/4 |
| Random documents, 8 KiB | 79,723 | 211,556 | 0/4 |
| Inventory, 30% mutations | 3,455 | 2,840 | 2/4 |
| Random hits, 1 million keys, 128 B | 263,556 | 233,476 | 3/4 |

The million-key random test also shows the cost of preparing the index.
Median open time was **356 ms vs 6 ms** and peak process memory was
**177 vs 162 MiB**, including the driver. Lookup throughput excludes opening.
The inventory trials split evenly, so there is no clear winner there.

[All 23 cases, p99 latency and reproduction steps](docs/paired-linux.md) ·
[Read and write trials](docs/paired-scale.csv) · [Application trials](docs/paired-apps.csv)

<details>
<summary>Earlier results and performance trade-offs</summary>

### Concurrent reads and cache changes

In the Windows MSVC session trace, single-threaded lookup throughput rose
from **1.72M to 2.84M lookups/s (+64.8%)** versus `6d8dedf`. Sessions,
catalog and document reads improved in the Windows run and both Linux runs.
Mixed inventory results varied with slow writes. The Linux warm-cache test
also shows how throughput changes from one to eight readers.

[Methods, trade-offs and trial data](docs/pr5-benchmarks.md) · [Repeat the application comparison](tools/compare_profiles.py)

### Earlier attendance benchmark against LevelDB

**How much does access pattern matter?** One million synthetic attendance records cover 100 sessions of 10,000 trainees. A lookup across all sessions can touch any of those records. A lookup in the latest session revisits a much smaller set.

![Windows throughput in operations per second for KV-Store and LevelDB 1.23. Random hits 586,035 vs 357,886. Recent hits 2,133,331 vs 442,887. Missing keys 5,579,756 vs 1,188,631. Check-ins 1,117 vs 1,108.](docs/assets/throughput.svg)

Across all sessions, indexed KV-Store handled **586,035 random hits/s**, 1.64× the paired LevelDB rate. In the latest session it reached **2.13 million hits/s**, 4.82× the paired rate. A check-in includes a synchronous write, and the two engines were within 1% on that workload.

[Interactive benchmark explorer](https://umesh-042.github.io/kv-store/) · [Windows report](docs/windows-indexed-reads.md) · [All 68 observations (CSV)](docs/windows-indexed-reads.csv) · [Benchmark source](tools/compare.cpp)



<details>
<summary><strong>Compare latency, check-ins and startup</strong></summary>

| Measurement · lower is better | KV-Store | LevelDB 1.23 |
|---|---:|---:|
| Random hit p99 | 3.45 µs | 4.60 µs |
| Latest-session hit p99 | 0.90 µs | 4.00 µs |
| Missing key p99 | 0.50 µs | 2.70 µs |
| Synchronous check-in p99 | 1,255.55 µs | 1,258.35 µs |
| Initial open | 100.34 ms | 13.71 ms |
| Reopen after 4,000 arrivals | 121.58 ms | 27.31 ms |

The p99 is the time within which 99% of calls finished in a trial. Each p99 shown is the median of four trial p99s. Open and reopen were measured once per engine. KV-Store scans its tables on open to validate records and rebuild indexes.

</details>

<details>
<summary><strong>See what indexing changed</strong></summary>

| Windows result | Original KV-Store | Indexed KV-Store |
|---|---:|---:|
| Random hits/s | 76,690 | 586,035 |
| Latest-session hits/s | 144,242 | 2,133,331 |
| Initial open | 2,953.62 ms | 100.34 ms |

Record offsets and hash tags narrow the search inside a block. Buffered reads reduce startup work. The indexed run used 3.06 MiB for lookup indexes and 1.19 MiB for Bloom filters in addition to the configured block cache. Total resident memory was unmeasured. [Design and separate Linux results](docs/indexed-reads.md)

</details>

**Scope.** One Windows machine, one application thread, warm reads after scanning all rosters, four paired trials, 1 MiB block caches and synchronous writes. LevelDB opened faster (13.71 ms vs 100.34 ms). Both verified every historical record and 4,000 arrivals after reopening. These measurements cover local embedded calls. [Run a small benchmark yourself](docs/user-guide.md#run-a-small-benchmark).

### Earlier Linux application comparison

The ranking changed with the workload. In a **separate Linux run** against the classic-level variant of LevelDB 1.20, repeated session reads favored KV-Store. LevelDB led on random 8 KiB values. The inventory ranking changed between runs. These are synthetic single-caller measurements.

| Workload | KV-Store ops/s | LevelDB ops/s |
|---|---:|---:|
| Sessions with frequent repeat reads | 2,174,568 | 765,361 |
| Catalog with 10% misses | 487,781 | 669,651 |
| Random 8 KiB documents | 77,117 | 445,675 |
| Inventory with updates and deletes | 5,380 | 5,839 |

[Four workload definitions, both runs and limitations](docs/workloads.md) · [Raw trial data](docs/workloads-linux.csv)

</details>

## Quick start

Clone the project or extract the source ZIP. Open the folder containing `build.cmd` and `Makefile` in your terminal. These examples create a small demo database inside the ignored `data` folder.

### Windows · VS Code PowerShell

Install Visual Studio Build Tools with **Desktop development with C++** and the Windows SDK, or put a recent thread-enabled MinGW-w64 `g++` on PATH. In VS Code, select **Terminal → New Terminal**.

```powershell
.\build.cmd
if ($LASTEXITCODE -ne 0) { throw 'Build or tests failed' }
$db = "data\demo-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\build\kv.exe $db put user:01 "Ada Lovelace"
.\build\kv.exe $db put user:02 "Alan Turing"
.\build\kv.exe $db get user:01
.\build\kv.exe $db scan user:
```

<details>
<summary>Troubleshoot C++ errors in VS Code</summary>

Open the repository root, the folder containing `build.cmd`. In
`src/kv_store.cpp`, use **Go to Definition** on `"kv_store.h"`. Confirm the
file is the project's `include/kv_store.h`. Benchmark folders under `build`
can contain copies from earlier revisions.

For the Microsoft C/C++ extension, choose the compiler you build with,
select C++17 and set the project include paths to `${workspaceFolder}/include`
and `${workspaceFolder}/src`. Avoid adding the whole tree recursively.
If a configuration provider or compilation database is active, check its
include paths too. Run **C/C++: Reset IntelliSense Database** after changing
the configuration. Use **Ctrl+Shift+M** to inspect the first remaining error.

To view staged changes without a pager, run `git --no-pager diff --cached --stat`.
If you are already in a pager, `q` returns control to the calling script and
any remaining commands can run.

</details>

### Linux · Bash

Install a recent `g++` with C++17 filesystem support and GNU Make.

```bash
make all test && (
  db="data/demo-$(date +%s)"
  ./build/kv "$db" put user:01 "Ada Lovelace"
  ./build/kv "$db" put user:02 "Alan Turing"
  ./build/kv "$db" get user:01
  ./build/kv "$db" scan user:
)
```

Look for **All checks passed**. The last two commands print the following lines. The scan separates each key and value with a tab.

```text
Ada Lovelace
user:01	Ada Lovelace
user:02	Alan Turing
```

Each command is a separate process. The successful `get` shows that the previous write survived closing the program. A manual flush is optional.

<details>
<summary>Run the downloadable kit and local HTTP demo</summary>

## Try the downloadable kit

On [Releases](https://github.com/UMESH-042/kv-store/releases), look for a v1.2.0 or later kit with `kv-server`. The v1.1.0 archives contain only the CLI. If the kit is unavailable, follow the [HTTP source build](docs/http-api.md#windows-quick-start) or the CLI quick start below.

1. Download the Windows x64 ZIP or Linux x64 tar.gz and matching `.sha256` file. [Verify the download](docs/maintainers.md#verify-a-download) and extract into a new writable folder.
2. Open [START-HERE.txt](docs/START-HERE.txt) for CLI commands, local server startup, token handling and shutdown. Back up closed databases before upgrading.
3. Try `node examples/shop.mjs` with Node 20+ in the server's launching terminal or import the [Postman collections](examples/postman). Use a trusted local machine. The token grants maintenance access.
4. Open `benchmark.html` offline. Select **HTTP API** to compare GET and PUT throughput and latency with one, two or four clients.

</details>

## How it works

| Operation | What the engine does |
|---|---|
| Write | Synchronizes a write-ahead log (WAL), then updates an ordered in-memory map. |
| Flush | Writes the map to an immutable sorted file (SSTable), publishes the active file list, then resets the log. |
| Read | Checks memory first, then searches newest tables first. Bloom filters rule out many misses. Indexes and a block cache reduce repeated work. |
| Compact | Merges sorted records, keeps the newest version and drops deletion markers when safe. |
| Recover | Reopens the tables listed in the manifest and replays the log. |

[System design and trade-offs](docs/system-design.md) · [Architecture diagram and crash recovery](docs/architecture.md) · [Implementation](src/kv_store.cpp) · [Regression tests](tests/test.cpp)

<details>
<summary>Explore the source code and recovery tests</summary>

## Explore the storage engine

[Follow a sale through the database](docs/engine-walkthrough.md) with a
[runnable C++ example](examples/trace_store.cpp). See why a receipt stays
deleted after reopening and how a batch survives a restart.

Open [the architecture](docs/architecture.md) and keep
[`include/kv_store.h`](include/kv_store.h) beside
[`src/kv_store.cpp`](src/kv_store.cpp). Trace one call at a time.

- **Read a key.** Follow `get()` through the MemTable, Bloom filter, block
  index and cache. What prevents a deleted key from reappearing?
- **Write a batch.** Follow `submit()` into `commit_group()`. Readers hold
  one slot each. The writer can sync the log while readers see the previous
  state, then takes all slots to publish the group together. See the
  [concurrency notes](docs/concurrent-reads.md).
- **Check recovery.** Find `test_reads_during_sync` and
  `test_publication_crashes` in [the tests](tests/test.cpp). Predict what a
  read will return before and after the write becomes visible.
- **Interpret a benchmark.** In the [workload guide](docs/workloads.md#inspect-inventory-latency),
  compare read and write percentiles separately. A combined p99 can hide
  occasional slow writes.

</details>

## Use it in C++

Compile [src/kv_store.cpp](src/kv_store.cpp) alongside your program and add `include/` to the header search path. Keep the store open across requests so the indexes and block cache can be reused.

```cpp
#include "kv_store.h"
#include <iostream>

int main() {
    KVStore db("data/bookmarks");
    db.put("link:01", "https://example.com");
    if (auto url = db.get("link:01")) {
        std::cout << *url << '\n';
    }
}
```

[Build a complete attendance example](docs/user-guide.md#embed-the-engine) that updates a record, deletes another, closes the store and checks the results after reopening.

**Using CMake?** Add the repository with `add_subdirectory` and link `KVStore::kvstore`. The [build guide](docs/building.md) includes a parent project and instructions for CTest.

### Write related keys together

The C++ API supports [write batches and group commit](docs/write-batches.md). Existing `put` and `erase` calls remain synchronous. Multiple waiting writers can share a log sync.

~~~cpp
WriteBatch batch;
batch.put("order:42", "paid").erase("pending:42");
db.write(batch);
~~~

Back up closed databases before upgrading. A multi-operation batch uses a new WAL format. [Flush before downgrading](docs/write-batches.md#compatibility).

## Command reference

Run `kv DIRECTORY COMMAND`. Use `.\build\kv.exe` on Windows or `./build/kv` on Linux in place of `kv`.

| Command | Effect |
|---|---|
| `put KEY VALUE` | Insert or replace a value. Quote arguments that contain spaces. |
| `get KEY` | Print the value. A missing key produces no output and exit code 1. |
| `del KEY` | Write a deletion marker that hides older versions. |
| `scan [PREFIX]` | Print matching live keys and values in key order. Omit the prefix for all keys. |
| `flush` | Write pending changes to a sorted table. |
| `compact` | Merge all tables and pending changes, keeping live values. |
| `stats` | Inspect tables, indexes and counters for this process. |
| `probe KEY ...` | Look up several keys in one process and show cache and filter activity. |

[See the same key go through an update, a flush and compaction →](docs/user-guide.md#watch-a-key-change)

## Before using real data

- One process owns each store. Threads can [read and scan concurrently](docs/concurrent-reads.md) on one instance. Reads can continue during WAL append and sync. Publishing a write group, flushing and compaction take exclusive access.
- Keys and values are binary strings up to 16 MiB each. Scans collect matching records in memory.
- Batches apply writes atomically. A read followed by a write is two operations. There are no read-write transactions, replication or snapshots.
- Tests cover selected process crashes. Power-loss durability remains unverified. Keep [backups of the closed database](docs/user-guide.md#back-up-and-restore).

[Setup and troubleshooting](docs/user-guide.md) · [Cache and write amplification](docs/benchmark-results.md) · [Attendance workload](docs/attendance.md) · [Original LevelDB study](docs/leveldb-comparison.md)

## Project resources

[Contributing](CONTRIBUTING.md) · [Build with CMake](docs/building.md) · [Dashboard, releases and regression tracking](docs/maintainers.md) · [Releases](https://github.com/UMESH-042/kv-store/releases)

KV-Store is available under the [MIT licence](LICENSE). LevelDB and RocksDB are optional comparison dependencies with their own licences.
