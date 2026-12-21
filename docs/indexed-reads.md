# Faster point reads in KV-Store

The optimized engine led on repeated access to the most recent session in both datasets. At 10 million rows, it handled 2.39 million recent-session lookups/s. Random lookups over all sessions were close, with LevelDB slightly ahead. Startup remains a significant weakness despite faster index construction.

These are single-threaded, warm, in-process results from a Linux VM. The reference is the C++ LevelDB 1.20 variant distributed with classic-level 3.0.0, with SSE4.2 CRC32C enabled. No RocksDB or native Windows measurements are included here.

## Results

### 10 million historical records

| Measurement | Original KV-Store | Indexed KV-Store | LevelDB alongside indexed |
|---|---:|---:|---:|
| Random successful lookups/s | 134,147 | 327,305 | 334,931 |
| Latest session lookups/s | 233,618 | 2,393,727 | 704,436 |
| Guaranteed misses/s | 2,204,019 | 2,771,297 | 837,513 |
| Random lookup p99 (µs) | 58.02 | 5.92 | 6.08 |
| Latest session p99 (µs) | 22.56 | 0.71 | 1.99 |
| Median roster of 10,000 (ms) | 2.08 | 2.09 | 2.43 |
| Synchronous check-ins/s | 1,639 | 1,672 | 1,661 |
| Initial open (ms) | 6,680.56 | 1,421.23 | 5.26 |
| Reopen after arrivals (ms) | 6,012.41 | 1,398.93 | 7.48 |

### 1 million historical records

| Measurement | Original KV-Store | Indexed KV-Store | LevelDB alongside indexed |
|---|---:|---:|---:|
| Random successful lookups/s | 156,280 | 521,376 | 361,615 |
| Latest session lookups/s | 238,805 | 2,050,850 | 585,287 |
| Guaranteed misses/s | 3,961,608 | 5,783,057 | 1,246,665 |
| Random lookup p99 (µs) | 51.64 | 3.71 | 14.02 |
| Latest session p99 (µs) | 30.46 | 0.67 | 2.11 |
| Median roster of 10,000 (ms) | 2.44 | 2.00 | 2.32 |
| Synchronous check-ins/s | 1,734 | 1,718 | 1,841 |
| Initial open (ms) | 540.32 | 79.62 | 3.31 |
| Reopen after arrivals (ms) | 498.91 | 99.55 | 5.53 |

The 10M latest-session result was 3.40× the paired LevelDB throughput. Across the whole history, the two engines each led in two of four trials. A 2.3% difference between their medians is too small to establish a clear winner. Synchronous check-in performance also varied between runs. The new work targets reads.

## What changed

1. **Opening an SSTable.** Read in 256 KiB windows, validate every record, and handle records that cross a window boundary or are larger than the window. The original path issued two file reads per record. Both paths validate ordering and checksums. Opening is still linear in the amount of table data.
2. **Filtering out misses.** Compute the key hash once. The seven Bloom probes access one group of up to 512 bits. A negative answer skips that run. Grouping reduces scattered memory reads, but the false-positive rate can change.
3. **Finding the right block.** Skip the table's shared key prefix and search packed eight-byte prefixes of block start keys. Compare full keys to resolve ties, including keys with embedded zero bytes. Prefix scans continue to use the original full-key search.
4. **Finding a record.** Each block now has a sequence of one-byte hash tags and 16-bit record offsets. A tag is only a hint. For every candidate, verify the record checksum and compare the full binary key. An exact tombstone ends the search, even when an older run still contains a value. Oversized records occupy their own block and start at offset zero.
5. **Loading a block.** Immutable tables use read-only file mappings when available. The LRU cache still owns its copies. If mapping fails, the engine uses checked file reads. Define KVSTORE_NO_MMAP at compile time to force that path. Never edit or truncate an open database externally. A mapped I/O fault can terminate the process.

The file format, synchronous WAL policy, publication order and user-facing key/value operations are unchanged. The test opened data created by the old engine. No migration or database deletion is required.

## The cost of the speedup

| Counter | 1M rows | 10M rows |
|---|---:|---:|
| Added lookup index capacity | 3,208,744 B | 31,825,280 B |
| Bloom bit array | 1,250,048 B | 12,500,032 B |
| Virtual table mapping | 39,650,000 B | 396,500,000 B |
| Full record decodes during point queries | 961,203 | 961,633 |

The extra index is about three bytes per physical record plus per-block metadata and spare capacity. This estimate excludes allocator overhead, full keys, temporary reconstruction hashes and OS-resident pages. Mapped bytes describe virtual file ranges. They are not a measurement of resident RAM. Both engines have a 1 MiB block cache setting, but total memory is not matched. An additional read index is one way KV-Store trades memory for speed.

The next startup experiment should persist index metadata and define when to detect damaged data. A fast open that defers verification changes what a successful open guarantees. Measure open, first correct lookup and full integrity scan separately.

## How the measurements were collected

- Linux x86-64 VM, AMD EPYC 9V74, GCC 14.2, C++17, -O2 -DNDEBUG, ext4 virtual disk. The same accelerated LevelDB static library was linked in both runs.
- The baseline generated the historical data via public puts, compacted both stores on tmpfs and closed them. Separate disk copies of the same closed seeds were used for the optimized and control comparisons. Fixture generation and copying were outside the timers. Both engines could use the OS page cache.
- At each size, a single caller reads every historical row by session, then issues four trials of 100,000 queries per pattern, alternating engine order. Seeds are 42–45. Last-session reads cover 10,000 trainees. The miss trace appends an x to existing keys. Rates include call timing and answer validation. The p99 column is the median of four trial p99s.
- Each engine performs 4,000 check-ins with a lookup and one synchronous write per new arrival. The single-threaded application rejects 4,000 retries. Every historical record and first timestamp is verified again after a clean reopen. The test does not simulate concurrent arrivals, cold storage, continuous compaction, network traffic or power loss.
- The original and optimized binaries ran separately. The paired LevelDB column uses the optimized run. Each control run also measured LevelDB, with raw observations below. This is an exploratory comparison on a shared host. No statistical significance is claimed.

## Run on Windows

Use VS Code PowerShell from the repository root with the MSYS2 UCRT64 LevelDB package installed. First run the regression tests and the same short comparison as before. Use a fresh directory for every run.

```powershell
.\build.cmd
if ($LASTEXITCODE -ne 0) { throw 'Engine tests failed' }
$run = 'build\indexed-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\compare.cmd $run 100 5 1000 | Tee-Object -FilePath "$run.txt"
if ($LASTEXITCODE -ne 0) { throw 'Comparison failed' }
.\build\kv.exe "$run\kv" stats
```

Look for **All checks passed** and **Comparison checks passed**. The stats command creates a new process, so the lookup counters reset. Use the saved comparison log for the original counters. A larger native run uses 10000 trainees, 100 sessions and 100000 reads per trial. It will generate both datasets on disk, which can take tens of minutes.

## Run a paired experiment

For a fresh Linux run with a packaged library, build with `make build/compare` for LevelDB or `make build/compare-rocks` for RocksDB. The latter requires librocksdb-dev. The manual GitHub Actions workflow **Compare KV-Store with LevelDB or RocksDB** offers both engines and two sizes. It installs the chosen Ubuntu package. No external library is needed for the normal engine build. The RocksDB option is pending independent verification.

For the reference LevelDB variant, follow the build instructions in [the original report](leveldb-comparison.md). To compare versions, create the compacted seed with the original executable on a memory-backed filesystem with sufficient free space, then run both executables with the same closed seed. Use the original version of the comparison tool that supports --copy-seed. Keep each program in its own build directory. For example, after saving the two binaries as build/original and build/indexed:

```bash
stage=$(mktemp -d /dev/shm/kv.XXXXXXXX)
./build/original build/seed-check 10000 1000 100000 "$stage/db"
./build/indexed build/new-run 10000 1000 100000 --copy-seed "$stage/db"
./build/original build/control-run 10000 1000 100000 --copy-seed "$stage/db"
```

## Raw logs

### Indexed · 10M

```text
leveldb=1.20 people=10000 sessions=1000 reads=100000 rounds=4 seed_mode=copy cache_bytes=1048576 buffer_bytes=16777216 sync=1 checksums=1 compression=0
engine=kv open_ms=1421.23
engine=leveldb open_ms=5.26
engine=kv phase=roster trial=1 ops=1000 wall_ms=2346.24 ops_s=426.21 p50_us=2088.28 p99_us=4889.31
engine=kv verified_history=10000000
engine=leveldb phase=roster trial=1 ops=1000 wall_ms=2722.73 ops_s=367.28 p50_us=2425.91 p99_us=5255.46
engine=leveldb verified_history=10000000
engine=kv phase=history trial=1 ops=100000 wall_ms=259.84 ops_s=384852.67 p50_us=1.99 p99_us=5.66
engine=leveldb phase=history trial=1 ops=100000 wall_ms=283.04 ops_s=353308.08 p50_us=2.30 p99_us=6.12
engine=kv phase=recent trial=1 ops=100000 wall_ms=45.18 ops_s=2213591.48 p50_us=0.30 p99_us=0.72
engine=leveldb phase=recent trial=1 ops=100000 wall_ms=144.76 ops_s=690790.39 p50_us=1.14 p99_us=2.08
engine=kv phase=missing trial=1 ops=100000 wall_ms=38.41 ops_s=2603441.16 p50_us=0.21 p99_us=1.18
engine=leveldb phase=missing trial=1 ops=100000 wall_ms=120.73 ops_s=828320.62 p50_us=0.88 p99_us=2.83
engine=leveldb phase=history trial=2 ops=100000 wall_ms=348.64 ops_s=286832.64 p50_us=2.51 p99_us=6.05
engine=kv phase=history trial=2 ops=100000 wall_ms=333.54 ops_s=299818.13 p50_us=2.30 p99_us=6.19
engine=leveldb phase=recent trial=2 ops=100000 wall_ms=149.74 ops_s=667833.45 p50_us=1.15 p99_us=1.91
engine=kv phase=recent trial=2 ops=100000 wall_ms=63.05 ops_s=1586049.44 p50_us=0.39 p99_us=0.91
engine=leveldb phase=missing trial=2 ops=100000 wall_ms=132.44 ops_s=755050.98 p50_us=0.91 p99_us=3.17
engine=kv phase=missing trial=2 ops=100000 wall_ms=50.57 ops_s=1977599.49 p50_us=0.21 p99_us=1.31
engine=kv phase=history trial=3 ops=100000 wall_ms=281.86 ops_s=354792.25 p50_us=2.16 p99_us=5.24
engine=leveldb phase=history trial=3 ops=100000 wall_ms=278.13 ops_s=359547.52 p50_us=2.34 p99_us=5.46
engine=kv phase=recent trial=3 ops=100000 wall_ms=38.85 ops_s=2573862.98 p50_us=0.29 p99_us=0.70
engine=leveldb phase=recent trial=3 ops=100000 wall_ms=139.26 ops_s=718082.13 p50_us=1.14 p99_us=2.00
engine=kv phase=missing trial=3 ops=100000 wall_ms=34.02 ops_s=2939152.60 p50_us=0.21 p99_us=1.28
engine=leveldb phase=missing trial=3 ops=100000 wall_ms=118.10 ops_s=846705.11 p50_us=0.87 p99_us=2.82
engine=leveldb phase=history trial=4 ops=100000 wall_ms=315.90 ops_s=316553.60 p50_us=2.44 p99_us=6.42
engine=kv phase=history trial=4 ops=100000 wall_ms=360.40 ops_s=277466.67 p50_us=2.03 p99_us=24.11
engine=leveldb phase=recent trial=4 ops=100000 wall_ms=136.38 ops_s=733239.90 p50_us=1.14 p99_us=1.97
engine=kv phase=recent trial=4 ops=100000 wall_ms=38.23 ops_s=2615720.52 p50_us=0.28 p99_us=0.67
engine=leveldb phase=missing trial=4 ops=100000 wall_ms=102.86 ops_s=972201.31 p50_us=0.75 p99_us=2.46
engine=kv phase=missing trial=4 ops=100000 wall_ms=33.84 ops_s=2954921.29 p50_us=0.21 p99_us=1.16
engine=kv phase=checkin trial=1 ops=1000 wall_ms=640.68 ops_s=1560.83 p50_us=570.29 p99_us=1735.50
engine=leveldb phase=checkin trial=1 ops=1000 wall_ms=564.09 ops_s=1772.77 p50_us=520.31 p99_us=1170.12
engine=leveldb phase=checkin trial=2 ops=1000 wall_ms=658.22 ops_s=1519.25 p50_us=565.57 p99_us=2183.01
engine=kv phase=checkin trial=2 ops=1000 wall_ms=602.76 ops_s=1659.05 p50_us=540.00 p99_us=1330.59
engine=kv phase=checkin trial=3 ops=1000 wall_ms=593.71 ops_s=1684.31 p50_us=512.62 p99_us=1635.78
engine=leveldb phase=checkin trial=3 ops=1000 wall_ms=610.83 ops_s=1637.11 p50_us=541.21 p99_us=1463.97
engine=leveldb phase=checkin trial=4 ops=1000 wall_ms=593.71 ops_s=1684.33 p50_us=541.91 p99_us=1285.37
engine=kv phase=checkin trial=4 ops=1000 wall_ms=583.41 ops_s=1714.06 p50_us=535.32 p99_us=1313.04
kv lookup_index_bytes=31825280 mapped_bytes=396500000 point_decodes=961633 bloom_bytes=12500032
engine=kv reopen_ms=1398.93
engine=kv verified_history=10000000
engine=kv verified_arrivals=4000 rejected_retries=4000
median engine=kv phase=history ops_s=327305.19 p50_us=2.10 p99_us=5.92
median engine=kv phase=recent ops_s=2393727.23 p50_us=0.30 p99_us=0.71
median engine=kv phase=missing ops_s=2771296.88 p50_us=0.21 p99_us=1.23
median engine=kv phase=checkin ops_s=1671.68 p50_us=537.66 p99_us=1483.18
engine=leveldb reopen_ms=7.48
engine=leveldb verified_history=10000000
engine=leveldb verified_arrivals=4000 rejected_retries=4000
median engine=leveldb phase=history ops_s=334930.84 p50_us=2.39 p99_us=6.08
median engine=leveldb phase=recent ops_s=704436.26 p50_us=1.14 p99_us=1.99
median engine=leveldb phase=missing ops_s=837512.87 p50_us=0.88 p99_us=2.83
median engine=leveldb phase=checkin ops_s=1660.72 p50_us=541.56 p99_us=1374.67
Comparison checks passed
```

### Original · 10M

```text
leveldb=1.20 people=10000 sessions=1000 reads=100000 rounds=4 seed_mode=copy cache_bytes=1048576 buffer_bytes=16777216 sync=1 checksums=1 compression=0
engine=kv open_ms=6680.56
engine=leveldb open_ms=7.13
engine=kv phase=roster trial=1 ops=1000 wall_ms=2358.62 ops_s=423.98 p50_us=2080.21 p99_us=5737.08
engine=kv verified_history=10000000
engine=leveldb phase=roster trial=1 ops=1000 wall_ms=2518.19 ops_s=397.11 p50_us=2393.46 p99_us=4515.26
engine=leveldb verified_history=10000000
engine=kv phase=history trial=1 ops=100000 wall_ms=666.43 ops_s=150053.40 p50_us=5.33 p99_us=49.20
engine=leveldb phase=history trial=1 ops=100000 wall_ms=315.36 ops_s=317098.97 p50_us=2.45 p99_us=11.86
engine=kv phase=recent trial=1 ops=100000 wall_ms=468.65 ops_s=213377.88 p50_us=3.13 p99_us=24.32
engine=leveldb phase=recent trial=1 ops=100000 wall_ms=141.31 ops_s=707650.70 p50_us=1.11 p99_us=1.94
engine=kv phase=missing trial=1 ops=100000 wall_ms=52.03 ops_s=1922069.94 p50_us=0.22 p99_us=1.93
engine=leveldb phase=missing trial=1 ops=100000 wall_ms=170.08 ops_s=587949.86 p50_us=0.82 p99_us=3.15
engine=leveldb phase=history trial=2 ops=100000 wall_ms=317.62 ops_s=314843.54 p50_us=2.44 p99_us=6.65
engine=kv phase=history trial=2 ops=100000 wall_ms=692.98 ops_s=144305.10 p50_us=5.38 p99_us=55.76
engine=leveldb phase=recent trial=2 ops=100000 wall_ms=142.86 ops_s=699981.16 p50_us=1.11 p99_us=2.03
engine=kv phase=recent trial=2 ops=100000 wall_ms=381.14 ops_s=262373.69 p50_us=3.10 p99_us=20.80
engine=leveldb phase=missing trial=2 ops=100000 wall_ms=142.60 ops_s=701267.05 p50_us=0.87 p99_us=2.88
engine=kv phase=missing trial=2 ops=100000 wall_ms=44.97 ops_s=2223472.60 p50_us=0.22 p99_us=1.13
engine=kv phase=history trial=3 ops=100000 wall_ms=806.53 ops_s=123987.97 p50_us=5.53 p99_us=61.93
engine=leveldb phase=history trial=3 ops=100000 wall_ms=279.05 ops_s=358364.53 p50_us=2.31 p99_us=5.58
engine=kv phase=recent trial=3 ops=100000 wall_ms=460.52 ops_s=217146.01 p50_us=3.21 p99_us=35.83
engine=leveldb phase=recent trial=3 ops=100000 wall_ms=152.47 ops_s=655858.88 p50_us=1.11 p99_us=2.13
engine=kv phase=missing trial=3 ops=100000 wall_ms=45.78 ops_s=2184564.89 p50_us=0.22 p99_us=1.64
engine=leveldb phase=missing trial=3 ops=100000 wall_ms=111.66 ops_s=895557.58 p50_us=0.77 p99_us=2.81
engine=leveldb phase=history trial=4 ops=100000 wall_ms=537.66 ops_s=185990.19 p50_us=2.44 p99_us=47.96
engine=kv phase=history trial=4 ops=100000 wall_ms=824.70 ops_s=121256.36 p50_us=5.44 p99_us=60.27
engine=leveldb phase=recent trial=4 ops=100000 wall_ms=150.89 ops_s=662734.69 p50_us=1.11 p99_us=2.02
engine=kv phase=recent trial=4 ops=100000 wall_ms=399.86 ops_s=250089.80 p50_us=3.11 p99_us=18.20
engine=leveldb phase=missing trial=4 ops=100000 wall_ms=91.42 ops_s=1093843.83 p50_us=0.75 p99_us=2.38
engine=kv phase=missing trial=4 ops=100000 wall_ms=38.39 ops_s=2605009.02 p50_us=0.21 p99_us=1.04
engine=kv phase=checkin trial=1 ops=1000 wall_ms=650.59 ops_s=1537.08 p50_us=501.69 p99_us=2888.85
engine=leveldb phase=checkin trial=1 ops=1000 wall_ms=484.49 ops_s=2064.02 p50_us=422.19 p99_us=1480.69
engine=leveldb phase=checkin trial=2 ops=1000 wall_ms=498.49 ops_s=2006.08 p50_us=444.39 p99_us=1311.40
engine=kv phase=checkin trial=2 ops=1000 wall_ms=487.53 ops_s=2051.17 p50_us=426.25 p99_us=2409.03
engine=kv phase=checkin trial=3 ops=1000 wall_ms=587.48 ops_s=1702.19 p50_us=456.43 p99_us=2719.36
engine=leveldb phase=checkin trial=3 ops=1000 wall_ms=575.16 ops_s=1738.66 p50_us=468.19 p99_us=2110.12
engine=leveldb phase=checkin trial=4 ops=1000 wall_ms=519.86 ops_s=1923.58 p50_us=445.16 p99_us=1769.24
engine=kv phase=checkin trial=4 ops=1000 wall_ms=634.86 ops_s=1575.15 p50_us=514.55 p99_us=3098.11
engine=kv reopen_ms=6012.41
engine=kv verified_history=10000000
engine=kv verified_arrivals=4000 rejected_retries=4000
median engine=kv phase=history ops_s=134146.54 p50_us=5.41 p99_us=58.02
median engine=kv phase=recent ops_s=233617.90 p50_us=3.12 p99_us=22.56
median engine=kv phase=missing ops_s=2204018.75 p50_us=0.22 p99_us=1.39
median engine=kv phase=checkin ops_s=1638.67 p50_us=479.06 p99_us=2804.11
engine=leveldb reopen_ms=10.77
engine=leveldb verified_history=10000000
engine=leveldb verified_arrivals=4000 rejected_retries=4000
median engine=leveldb phase=history ops_s=315971.26 p50_us=2.44 p99_us=9.25
median engine=leveldb phase=recent ops_s=681357.93 p50_us=1.11 p99_us=2.03
median engine=leveldb phase=missing ops_s=798412.32 p50_us=0.80 p99_us=2.85
median engine=leveldb phase=checkin ops_s=1964.83 p50_us=444.77 p99_us=1624.96
Comparison checks passed
```

### Indexed · 1M

```text
leveldb=1.20 people=10000 sessions=100 reads=100000 rounds=4 seed_mode=copy cache_bytes=1048576 buffer_bytes=16777216 sync=1 checksums=1 compression=0
engine=kv open_ms=79.62
engine=leveldb open_ms=3.31
engine=kv phase=roster trial=1 ops=100 wall_ms=203.25 ops_s=492.01 p50_us=1996.97 p99_us=2630.39
engine=kv verified_history=1000000
engine=leveldb phase=roster trial=1 ops=100 wall_ms=255.93 ops_s=390.73 p50_us=2321.78 p99_us=7865.48
engine=leveldb verified_history=1000000
engine=kv phase=history trial=1 ops=100000 wall_ms=156.54 ops_s=638818.26 p50_us=1.26 p99_us=2.46
engine=leveldb phase=history trial=1 ops=100000 wall_ms=266.62 ops_s=375067.15 p50_us=1.74 p99_us=4.85
engine=kv phase=recent trial=1 ops=100000 wall_ms=59.71 ops_s=1674765.25 p50_us=0.23 p99_us=0.59
engine=leveldb phase=recent trial=1 ops=100000 wall_ms=160.99 ops_s=621166.46 p50_us=1.11 p99_us=2.06
engine=kv phase=missing trial=1 ops=100000 wall_ms=16.34 ops_s=6119311.02 p50_us=0.08 p99_us=0.48
engine=leveldb phase=missing trial=1 ops=100000 wall_ms=85.78 ops_s=1165723.45 p50_us=0.47 p99_us=2.19
engine=leveldb phase=history trial=2 ops=100000 wall_ms=380.80 ops_s=262603.64 p50_us=1.85 p99_us=48.11
engine=kv phase=history trial=2 ops=100000 wall_ms=208.54 ops_s=479529.69 p50_us=1.34 p99_us=3.65
engine=leveldb phase=recent trial=2 ops=100000 wall_ms=182.01 ops_s=549406.76 p50_us=1.13 p99_us=2.10
engine=kv phase=recent trial=2 ops=100000 wall_ms=47.09 ops_s=2123809.11 p50_us=0.24 p99_us=0.67
engine=leveldb phase=missing trial=2 ops=100000 wall_ms=75.32 ops_s=1327607.52 p50_us=0.47 p99_us=2.62
engine=kv phase=missing trial=2 ops=100000 wall_ms=14.59 ops_s=6854486.92 p50_us=0.08 p99_us=0.51
engine=kv phase=history trial=3 ops=100000 wall_ms=177.55 ops_s=563222.53 p50_us=1.40 p99_us=3.77
engine=leveldb phase=history trial=3 ops=100000 wall_ms=267.29 ops_s=374121.17 p50_us=1.82 p99_us=7.14
engine=kv phase=recent trial=3 ops=100000 wall_ms=45.32 ops_s=2206299.65 p50_us=0.24 p99_us=0.66
engine=leveldb phase=recent trial=3 ops=100000 wall_ms=156.45 ops_s=639191.55 p50_us=1.11 p99_us=2.11
engine=kv phase=missing trial=3 ops=100000 wall_ms=18.36 ops_s=5446802.28 p50_us=0.08 p99_us=0.49
engine=leveldb phase=missing trial=3 ops=100000 wall_ms=68.17 ops_s=1466971.93 p50_us=0.46 p99_us=2.02
engine=leveldb phase=history trial=4 ops=100000 wall_ms=286.44 ops_s=349108.59 p50_us=1.83 p99_us=20.89
engine=kv phase=history trial=4 ops=100000 wall_ms=638.21 ops_s=156687.15 p50_us=1.67 p99_us=60.66
engine=leveldb phase=recent trial=4 ops=100000 wall_ms=215.72 ops_s=463556.42 p50_us=1.12 p99_us=3.85
engine=kv phase=recent trial=4 ops=100000 wall_ms=50.56 ops_s=1977890.35 p50_us=0.25 p99_us=0.72
engine=leveldb phase=missing trial=4 ops=100000 wall_ms=87.46 ops_s=1143346.55 p50_us=0.50 p99_us=2.40
engine=kv phase=missing trial=4 ops=100000 wall_ms=22.36 ops_s=4471317.06 p50_us=0.08 p99_us=0.60
engine=kv phase=checkin trial=1 ops=1000 wall_ms=1642.11 ops_s=608.97 p50_us=1169.76 p99_us=6389.30
engine=leveldb phase=checkin trial=1 ops=1000 wall_ms=627.21 ops_s=1594.35 p50_us=488.40 p99_us=2747.68
engine=leveldb phase=checkin trial=2 ops=1000 wall_ms=941.68 ops_s=1061.93 p50_us=837.33 p99_us=2712.54
engine=kv phase=checkin trial=2 ops=1000 wall_ms=728.29 ops_s=1373.07 p50_us=571.51 p99_us=2882.41
engine=kv phase=checkin trial=3 ops=1000 wall_ms=484.55 ops_s=2063.79 p50_us=431.84 p99_us=1347.89
engine=leveldb phase=checkin trial=3 ops=1000 wall_ms=478.89 ops_s=2088.15 p50_us=418.21 p99_us=1547.51
engine=leveldb phase=checkin trial=4 ops=1000 wall_ms=425.64 ops_s=2349.41 p50_us=398.64 p99_us=851.94
engine=kv phase=checkin trial=4 ops=1000 wall_ms=454.68 ops_s=2199.37 p50_us=410.46 p99_us=1220.34
kv lookup_index_bytes=3208744 mapped_bytes=39650000 point_decodes=961203 bloom_bytes=1250048
engine=kv reopen_ms=99.55
engine=kv verified_history=1000000
engine=kv verified_arrivals=4000 rejected_retries=4000
median engine=kv phase=history ops_s=521376.11 p50_us=1.37 p99_us=3.71
median engine=kv phase=recent ops_s=2050849.73 p50_us=0.24 p99_us=0.67
median engine=kv phase=missing ops_s=5783056.65 p50_us=0.08 p99_us=0.50
median engine=kv phase=checkin ops_s=1718.43 p50_us=501.67 p99_us=2115.15
engine=leveldb reopen_ms=5.53
engine=leveldb verified_history=1000000
engine=leveldb verified_arrivals=4000 rejected_retries=4000
median engine=leveldb phase=history ops_s=361614.88 p50_us=1.83 p99_us=14.02
median engine=leveldb phase=recent ops_s=585286.61 p50_us=1.12 p99_us=2.11
median engine=leveldb phase=missing ops_s=1246665.49 p50_us=0.47 p99_us=2.30
median engine=leveldb phase=checkin ops_s=1841.25 p50_us=453.31 p99_us=2130.02
Comparison checks passed
```

### Original · 1M

```text
leveldb=1.20 people=10000 sessions=100 reads=100000 rounds=4 seed_mode=copy cache_bytes=1048576 buffer_bytes=16777216 sync=1 checksums=1 compression=0
engine=kv open_ms=540.32
engine=leveldb open_ms=5.41
engine=kv phase=roster trial=1 ops=100 wall_ms=256.91 ops_s=389.24 p50_us=2435.87 p99_us=4846.55
engine=kv verified_history=1000000
engine=leveldb phase=roster trial=1 ops=100 wall_ms=323.44 ops_s=309.18 p50_us=2880.11 p99_us=7327.90
engine=leveldb verified_history=1000000
engine=kv phase=history trial=1 ops=100000 wall_ms=658.18 ops_s=151934.84 p50_us=4.43 p99_us=51.49
engine=leveldb phase=history trial=1 ops=100000 wall_ms=200.45 ops_s=498866.58 p50_us=1.63 p99_us=2.86
engine=kv phase=recent trial=1 ops=100000 wall_ms=410.40 ops_s=243663.68 p50_us=3.08 p99_us=26.22
engine=leveldb phase=recent trial=1 ops=100000 wall_ms=146.05 ops_s=684689.33 p50_us=1.10 p99_us=1.94
engine=kv phase=missing trial=1 ops=100000 wall_ms=25.03 ops_s=3994750.26 p50_us=0.08 p99_us=0.72
engine=leveldb phase=missing trial=1 ops=100000 wall_ms=70.60 ops_s=1416472.83 p50_us=0.45 p99_us=2.08
engine=leveldb phase=history trial=2 ops=100000 wall_ms=288.00 ops_s=347227.35 p50_us=1.84 p99_us=14.49
engine=kv phase=history trial=2 ops=100000 wall_ms=713.93 ops_s=140070.63 p50_us=4.44 p99_us=66.42
engine=leveldb phase=recent trial=2 ops=100000 wall_ms=169.39 ops_s=590344.48 p50_us=1.12 p99_us=2.13
engine=kv phase=recent trial=2 ops=100000 wall_ms=427.45 ops_s=233945.74 p50_us=3.10 p99_us=34.71
engine=leveldb phase=missing trial=2 ops=100000 wall_ms=75.43 ops_s=1325768.52 p50_us=0.45 p99_us=2.06
engine=kv phase=missing trial=2 ops=100000 wall_ms=22.89 ops_s=4368527.21 p50_us=0.08 p99_us=0.59
engine=kv phase=history trial=3 ops=100000 wall_ms=622.57 ops_s=160624.34 p50_us=4.51 p99_us=51.80
engine=leveldb phase=history trial=3 ops=100000 wall_ms=209.41 ops_s=477536.33 p50_us=1.64 p99_us=3.46
engine=kv phase=recent trial=3 ops=100000 wall_ms=538.23 ops_s=185793.62 p50_us=3.06 p99_us=39.81
engine=leveldb phase=recent trial=3 ops=100000 wall_ms=159.49 ops_s=627016.83 p50_us=1.10 p99_us=1.91
engine=kv phase=missing trial=3 ops=100000 wall_ms=25.46 ops_s=3928466.40 p50_us=0.08 p99_us=0.59
engine=leveldb phase=missing trial=3 ops=100000 wall_ms=58.87 ops_s=1698602.55 p50_us=0.43 p99_us=1.85
engine=leveldb phase=history trial=4 ops=100000 wall_ms=192.86 ops_s=518522.28 p50_us=1.59 p99_us=2.83
engine=kv phase=history trial=4 ops=100000 wall_ms=538.48 ops_s=185706.61 p50_us=4.42 p99_us=43.68
engine=leveldb phase=recent trial=4 ops=100000 wall_ms=123.63 ops_s=808833.50 p50_us=1.09 p99_us=1.64
engine=kv phase=recent trial=4 ops=100000 wall_ms=355.60 ops_s=281215.70 p50_us=3.00 p99_us=10.04
engine=leveldb phase=missing trial=4 ops=100000 wall_ms=60.39 ops_s=1655999.30 p50_us=0.44 p99_us=1.98
engine=kv phase=missing trial=4 ops=100000 wall_ms=25.87 ops_s=3866204.88 p50_us=0.08 p99_us=0.66
engine=kv phase=checkin trial=1 ops=1000 wall_ms=755.56 ops_s=1323.53 p50_us=657.42 p99_us=2686.72
engine=leveldb phase=checkin trial=1 ops=1000 wall_ms=608.86 ops_s=1642.41 p50_us=538.07 p99_us=1672.19
engine=leveldb phase=checkin trial=2 ops=1000 wall_ms=538.99 ops_s=1855.32 p50_us=490.66 p99_us=1260.80
engine=kv phase=checkin trial=2 ops=1000 wall_ms=618.33 ops_s=1617.25 p50_us=520.03 p99_us=2153.56
engine=kv phase=checkin trial=3 ops=1000 wall_ms=540.20 ops_s=1851.18 p50_us=470.30 p99_us=1914.36
engine=leveldb phase=checkin trial=3 ops=1000 wall_ms=498.04 ops_s=2007.86 p50_us=432.10 p99_us=1384.10
engine=leveldb phase=checkin trial=4 ops=1000 wall_ms=494.40 ops_s=2022.65 p50_us=443.83 p99_us=1267.82
engine=kv phase=checkin trial=4 ops=1000 wall_ms=498.83 ops_s=2004.71 p50_us=439.25 p99_us=1312.55
engine=kv reopen_ms=498.91
engine=kv verified_history=1000000
engine=kv verified_arrivals=4000 rejected_retries=4000
median engine=kv phase=history ops_s=156279.59 p50_us=4.43 p99_us=51.64
median engine=kv phase=recent ops_s=238804.71 p50_us=3.07 p99_us=30.46
median engine=kv phase=missing ops_s=3961608.33 p50_us=0.08 p99_us=0.63
median engine=kv phase=checkin ops_s=1734.22 p50_us=495.17 p99_us=2033.96
engine=leveldb reopen_ms=5.26
engine=leveldb verified_history=1000000
engine=leveldb verified_arrivals=4000 rejected_retries=4000
median engine=leveldb phase=history ops_s=488201.45 p50_us=1.64 p99_us=3.16
median engine=leveldb phase=recent ops_s=655853.08 p50_us=1.10 p99_us=1.93
median engine=leveldb phase=missing ops_s=1536236.06 p50_us=0.45 p99_us=2.02
median engine=leveldb phase=checkin ops_s=1931.59 p50_us=467.25 p99_us=1325.96
Comparison checks passed
```
