# KV-Store

**[Open the benchmark explorer ↗](https://umesh-042.github.io/kv-store/)** · [Quick start](#quick-start) · [Architecture](docs/architecture.md) · [User guide](docs/user-guide.md)

KV-Store is a C++17 database that saves keys and values in a local directory on Windows or Linux. An attendance system inspired the project. How does a check-in survive a restart, and how can we find it quickly?

Try the [command-line kit](docs/kit-guide.md) from [Releases](https://github.com/UMESH-042/kv-store/releases), embed the engine in [C++](examples/attendance.cpp), or connect a Node.js client through the [local HTTP API](docs/http-api.md).

## Quick start

From the repository root, run the commands for your platform. Each command opens the same database in a new process. The final lookup should print `present`.

**Windows PowerShell** · Install Visual Studio Build Tools with Desktop development with C++ and the Windows SDK, or use MinGW-w64.

```powershell
.\build.cmd
if ($LASTEXITCODE -ne 0) { throw "Build or tests failed" }
$db = "data\demo-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\build\kv.exe $db put session:01:trainee:42 present
.\build\kv.exe $db get session:01:trainee:42
```

**Linux** · Install GNU Make and a C++17 compiler.

```bash
make all test && (
  db="data/demo-$(date +%s)"
  ./build/kv "$db" put session:01:trainee:42 present
  ./build/kv "$db" get session:01:trainee:42
)
```

[Build with CMake](docs/building.md) · [CLI commands and troubleshooting](docs/user-guide.md)

## Benchmarks

[Explore 23 Linux cases](https://umesh-042.github.io/kv-store/#linux) or [read the full report](docs/paired-linux.md). These are synthetic, single-caller medians from four trials per engine on a shared Linux VM. The comparison uses KV-Store `962428e` and the LevelDB 1.20 variant in classic-level 3.0.0.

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

**Earlier Windows experiments** cover [attendance with LevelDB 1.23](https://umesh-042.github.io/kv-store/#embedded) and [local HTTP requests](https://umesh-042.github.io/kv-store/#http). Their workloads and builds differ from the Linux study. Compare results within each experiment.

[Offline dashboard](https://github.com/UMESH-042/kv-store/raw/refs/heads/main/docs/benchmark.html) · [Application CSV](docs/paired-apps.csv) · [Read and write CSV](docs/paired-scale.csv)

## How it works

| Operation | What the engine does |
|---|---|
| Write | Synchronizes a write-ahead log (WAL), then updates an ordered in-memory map. |
| Flush | Writes the map to an immutable sorted file (SSTable), publishes the active file list, then resets the log. |
| Read | Checks memory first, then searches newest tables first. Bloom filters rule out many misses. Indexes and a block cache reduce repeated work. |
| Compact | Merges sorted records, keeps the newest version and drops deletion markers when safe. |
| Recover | Reopens the tables listed in the manifest and replays the log. |

[System design and trade-offs](docs/system-design.md) · [Architecture diagram and crash recovery](docs/architecture.md) · [Implementation](src/kv_store.cpp) · [Regression tests](tests/test.cpp)

[Follow a write through the code](docs/engine-walkthrough.md) · [Atomic batches](docs/write-batches.md) · [Concurrent reads](docs/concurrent-reads.md)

## Before using real data

- One process owns each store. Threads can [read and scan concurrently](docs/concurrent-reads.md) on one instance. Reads can continue during WAL append and sync. Publishing a write group, flushing and compaction take exclusive access.
- Keys and values are binary strings up to 16 MiB each. Scans collect matching records in memory.
- Batches apply writes atomically. A read followed by a write is two operations. There are no read-write transactions, replication or snapshots.
- Tests cover selected process crashes. Power-loss durability remains unverified. Keep [backups of the closed database](docs/user-guide.md#back-up-and-restore).

[Contributing](CONTRIBUTING.md) · [Maintainer guide](docs/maintainers.md) · [MIT licence](LICENSE)
