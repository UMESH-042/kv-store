# KV-Store vs LevelDB on synthetic attendance data

These are historical measurements of the engine before indexed point reads. See [the follow-up comparison](indexed-reads.md) for the current design and its memory trade-offs.

**LevelDB was faster at finding stored keys. KV-Store rejected absent keys faster.** With 10 million rows, LevelDB completed 2.66 times as many successful random lookups per second. KV-Store completed 2.85 times as many guaranteed misses per second. Opening KV-Store took over six seconds. A server should open the engine once and reuse it.

The Linux reference run compares KV-Store to the C++ LevelDB 1.20 variant distributed in classic-level 3.0.0 with hardware CRC32C enabled. These results apply to this workload and build. Repeating with the packaged LevelDB library via the manual GitHub workflow provides a separate measurement.

## Paired results

| Measurement | KV-Store 1M | LevelDB 1M | KV-Store 10M | LevelDB 10M |
|---|---:|---:|---:|---:|
| Successful random lookups/s | 150,988 | 428,966 | 107,535 | 286,154 |
| Successful last-session lookups/s | 242,067 | 724,750 | 232,793 | 648,324 |
| Guaranteed misses/s | 4,227,526 | 1,659,885 | 2,115,392 | 741,447 |
| Synchronous check-ins/s | 1,213 | 1,071 | 1,926 | 1,858 |
| Random lookup p99 | 31.88 µs | 3.39 µs | 64.36 µs | 6.22 µs |
| Check-in p99 | 5.43 ms | 5.78 ms | 2.66 ms | 2.41 ms |
| Median scan of 10,000 people | 2.14 ms | 2.33 ms | 2.07 ms | 2.51 ms |
| Initial open | 539.56 ms | 7.24 ms | 6,230.95 ms | 4.99 ms |
| Reopen after check-ins | 525.67 ms | 9.41 ms | 6,058.72 ms | 10.07 ms |
| Compacted table data, decimal MB | 39.65 | 21.55 | 396.50 | 215.48 |

At each size, each engine processed 1.2 million timed point queries, accepted 4,000 new arrivals, rejected all 4,000 sequential retries and retained the first timestamps after reopening. Full historical scans matched the expected key and status of every trainee both before and after the check-ins.

## What to investigate next

- **Opening the database.** KV-Store reads every record on open to reconstruct block indexes and Bloom filters. Try storing this metadata alongside each table. Measure time to open, time to first correct read and the cost of detecting corruption before and after the change.
- **Finding a stored key.** KV-Store locates a block, then decodes records sequentially within it. This LevelDB build can binary-search offsets inside a block before a shorter scan. Measure how many records KV-Store decodes per successful lookup before experimenting with an extra index.
- **Missing keys.** A single compacted KV-Store table and its in-memory Bloom filter favor quick negative answers. The benchmark deliberately uses 100% misses in this phase. The result does not predict performance for a typical request mix.
- **Writes.** The 10M check-in rate difference is only 3.7% and the per-trial ranges overlap. Neither engine established a reliable write advantage. A sustained write test that includes compactions would answer a different question.
- **Space.** LevelDB table files took about 46% less space here. Even with general-purpose compression disabled, prefix sharing helps on keys with repeated session IDs. The difference includes all format overheads.

## Why the library build matters

The first run used the portable checksum code. A check of the LevelDB build configuration identified its optional hardware CRC32C path. The second run enabled SSE4.2 for that implementation, verified the accelerated checksum on a known test string and reused fresh copies of the same closed databases. The engines still verified checksums in both runs.

| LevelDB successful lookups/s | Portable 1M | Accelerated 1M | Portable 10M | Accelerated 10M |
|---|---:|---:|---:|---:|
| History | 191,271 | 428,966 | 107,816 | 286,154 |
| Last session | 225,526 | 724,750 | 157,990 | 648,324 |

At 10M rows, the portable run put KV-Store ahead on last-session reads (186,658/s vs 157,990/s). The accelerated run reversed that ranking. The main table therefore uses the accelerated results for **both** engines from the same run. VM load also varied between runs. The raw log below includes both versions for scrutiny.

## How the comparison works

Both engines ran in the same C++17 executable on one Linux x86-64 VM (AMD EPYC 9V74, GCC 14.2.0, -O2 -DNDEBUG, ext4 virtual disk). The reference library is the LevelDB **1.20 variant bundled with classic-level 3.0.0**, built from its C++ source. No JavaScript runs in the benchmark. The main results use its x86 SSE4.2 CRC32C path, with a separate portable build as a sensitivity check. The packaged library used by the optional workflow or Windows instructions can differ.

1. Generate 10,000 synthetic trainees for each of 100 or 1,000 sessions. Both engines use the shared attendance key, status and query generators. A record has a 17-byte key and a 4–7 byte historical status. The same session-first ordering favors roster scans.
2. Seed both engines in fresh memory-backed directories. Request full compaction, close both and copy their files to the test disk. Setup time is excluded. Results for this compacted layout should be compared within each run. The earlier standalone attendance benchmark used a different layout.
3. Use a 1 MiB block cache setting, a 16 MiB write threshold or buffer, approximately 4 KiB blocks, 10 Bloom bits per key and no general-purpose compression. Both verify checksums. The algorithms and memory budgets differ. LevelDB can use memory-mapped pages directly and uses shared prefixes within blocks. KV-Store stores complete keys and checksums per record. A cache setting does not limit total process memory.
4. Measure opening once per engine, then materialize each session as the same ordered C++ map. Time each scan separately, excluding verification. Verify every historical key and status. This warms OS caches before point lookups. KV-Store eagerly validates data and rebuilds its indexes during open. LevelDB can defer work until reads. Open time alone does not measure time to validate the whole database.
5. Run four paired trials, reversing engine order each trial. Each trial has 100,000 random successful reads across all sessions, 100,000 in the newest historical session and 100,000 guaranteed misses. Misses append an x to each history key. Both engines get the exact same pre-generated queries (seeds 42–45). Both retain caches between phases. Throughput includes timers and checking answers. Per-call latency excludes validation. Tables report the median of trial rates and of trial p99s, using the middle pair for four trials.
6. Use one application thread and four new sessions with 1,000 distinct arrivals each. Check for an existing key before writing. Each timed write requests a synchronous log update. KV-Store uses fsync and the Linux LevelDB build uses fdatasync on the log with WriteOptions::sync enabled. These are comparable requests for durability with different implementations. Neither writer batches arrivals. The small write phase fits in memory without sustained compaction.
7. Retry each check-in with a later timestamp outside the timer. After a clean close and reopen, verify every first timestamp and all historical rosters. A single writer avoids races in the check followed by the write. Testing power failure, concurrent clients and atomic multi-writer check-ins requires separate experiments.

**Limits.** These are warm embedded operations on a shared VM. No network traffic, web server, authentication, concurrent requests or sustained ingestion were measured. Small differences, especially sync latency, can reflect storage variability. The startup and scan phases run once per dataset. All table byte counts sum the closed seed's SSTable files only, excluding logs, manifests and memory.

## Run from GitHub

Push the patch to the repository's default branch. Under Actions choose **Compare KV-Store with LevelDB or RocksDB**, then **Run workflow** and select leveldb. Start with 1m. The workflow builds against Ubuntu's packaged LevelDB, generates temporary fixtures and prints the measurements in the job summary. Open the paired trials step for full output. Runs are manual and use GitHub Actions minutes. The normal build remains independent of LevelDB.

## Run from VS Code on Windows

Open a PowerShell terminal in the project folder. Install [LevelDB for MSYS2 UCRT64](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-leveldb) once. Accept the package installation prompt. The optional comparison uses UCRT64 g++ for compatibility with the packaged library. The existing Visual Studio build remains available.

```powershell
Set-Location 'D:\kv-store-windows\kv-store'
& 'C:\msys64\usr\bin\bash.exe' -lc 'pacman -S --needed mingw-w64-ucrt-x86_64-leveldb'
if ($LASTEXITCODE -ne 0) { throw 'LevelDB installation failed' }
```

Start with 500 historical rows. The arguments specify a fresh output directory, trainees, sessions and reads per pattern per trial.

```powershell
$run = "build\paired-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\compare.cmd $run 100 5 1000
if ($LASTEXITCODE -ne 0) { throw 'Comparison failed' }
```

Look for **Comparison checks passed**. For a larger run use the following command. Direct generation synchronizes individual inserts in both databases. A million rows per engine can take tens of minutes or longer. This time is excluded from the measured phases.

```powershell
$run = "build\paired-1m-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\compare.cmd $run 10000 100 100000 | Tee-Object -FilePath "$run.txt"
if ($LASTEXITCODE -ne 0) { throw 'Comparison failed' }
```

## Reproduce on Linux

On Ubuntu, install g++, make and libleveldb-dev. Both the destination and the optional staging directory must be new. Stage on a tmpfs with sufficient space, then perform every measurement against the destination. Omitting staging builds both histories directly at the destination.

```bash
make build/compare
./build/compare build/demo 100 5 1000
./build/compare build/test-1m 10000 100 100000 /dev/shm/seed-1m
```

For the exact reference variant on x86-64, use the C++ source in the classic-level 3.0.0 package. The commands below need npm, tar, Bash and the C++ build tools. They build separate binaries with and without the LevelDB SSE4.2 CRC32C implementation. The second comparison copies the closed seed produced by the first. Only use --copy-seed with a trusted, closed staging directory from this tool.

```bash
mkdir -p build/classic
npm pack classic-level@3.0.0 --ignore-scripts --pack-destination build/classic
tar -xzf build/classic/classic-level-3.0.0.tgz -C build/classic
src=build/classic/package/deps/leveldb/leveldb-1.20
bash tools/build-classic-level.sh "$src" portable
bash tools/build-classic-level.sh "$src" sse42
for sessions in 100 1000; do
    stage=$(mktemp -d /dev/shm/paired.XXXXXXXX)
    ./build/compare-portable "build/portable-$sessions" 10000 "$sessions" 100000 "$stage/db"
    ./build/compare-sse42 "build/sse42-$sessions" 10000 "$sessions" 100000 --copy-seed "$stage/db"
done
```

The program keeps generated databases. Use new directories for repetitions. The benchmark compares results only after all checks pass.

[LevelDB synchronous writes](https://github.com/google/leveldb/blob/main/doc/index.md#synchronous-writes) · [LevelDB options](https://github.com/google/leveldb/blob/main/include/leveldb/options.h)

## Raw run logs

### SSE4.2 · 1M historical rows

```text
leveldb=1.20 people=10000 sessions=100 reads=100000 rounds=4 seed_mode=copy cache_bytes=1048576 buffer_bytes=16777216 sync=1 checksums=1 compression=0
engine=kv open_ms=539.56
engine=leveldb open_ms=7.24
engine=kv phase=roster trial=1 ops=100 wall_ms=249.59 ops_s=400.65 p50_us=2138.22 p99_us=4934.63
engine=kv verified_history=1000000
engine=leveldb phase=roster trial=1 ops=100 wall_ms=274.29 ops_s=364.58 p50_us=2334.72 p99_us=5069.78
engine=leveldb verified_history=1000000
engine=kv phase=history trial=1 ops=100000 wall_ms=763.99 ops_s=130892.46 p50_us=5.09 p99_us=48.66
engine=leveldb phase=history trial=1 ops=100000 wall_ms=251.82 ops_s=397112.53 p50_us=1.91 p99_us=14.82
engine=kv phase=recent trial=1 ops=100000 wall_ms=381.79 ops_s=261923.54 p50_us=3.06 p99_us=11.96
engine=leveldb phase=recent trial=1 ops=100000 wall_ms=137.36 ops_s=727992.57 p50_us=1.08 p99_us=1.99
engine=kv phase=missing trial=1 ops=100000 wall_ms=21.48 ops_s=4655257.47 p50_us=0.08 p99_us=0.59
engine=leveldb phase=missing trial=1 ops=100000 wall_ms=62.41 ops_s=1602301.85 p50_us=0.50 p99_us=2.08
engine=leveldb phase=history trial=2 ops=100000 wall_ms=232.35 ops_s=430389.62 p50_us=1.91 p99_us=3.17
engine=kv phase=history trial=2 ops=100000 wall_ms=668.45 ops_s=149598.73 p50_us=4.91 p99_us=34.80
engine=leveldb phase=recent trial=2 ops=100000 wall_ms=137.41 ops_s=727742.43 p50_us=1.09 p99_us=1.74
engine=kv phase=recent trial=2 ops=100000 wall_ms=409.33 ops_s=244299.05 p50_us=3.12 p99_us=10.32
engine=leveldb phase=missing trial=2 ops=100000 wall_ms=58.23 ops_s=1717469.09 p50_us=0.45 p99_us=1.95
engine=kv phase=missing trial=2 ops=100000 wall_ms=26.95 ops_s=3710418.05 p50_us=0.08 p99_us=0.62
engine=kv phase=history trial=3 ops=100000 wall_ms=566.34 ops_s=176572.43 p50_us=4.62 p99_us=25.38
engine=leveldb phase=history trial=3 ops=100000 wall_ms=215.02 ops_s=465078.84 p50_us=1.84 p99_us=3.06
engine=kv phase=recent trial=3 ops=100000 wall_ms=425.12 ops_s=235225.37 p50_us=3.06 p99_us=14.45
engine=leveldb phase=recent trial=3 ops=100000 wall_ms=138.55 ops_s=721757.72 p50_us=1.08 p99_us=1.39
engine=kv phase=missing trial=3 ops=100000 wall_ms=20.59 ops_s=4857425.34 p50_us=0.08 p99_us=0.54
engine=leveldb phase=missing trial=3 ops=100000 wall_ms=55.10 ops_s=1814867.08 p50_us=0.44 p99_us=1.90
engine=leveldb phase=history trial=4 ops=100000 wall_ms=233.90 ops_s=427541.57 p50_us=1.88 p99_us=3.61
engine=kv phase=history trial=4 ops=100000 wall_ms=656.26 ops_s=152377.99 p50_us=4.69 p99_us=28.95
engine=leveldb phase=recent trial=4 ops=100000 wall_ms=205.00 ops_s=487804.61 p50_us=1.09 p99_us=3.26
engine=kv phase=recent trial=4 ops=100000 wall_ms=416.95 ops_s=239835.17 p50_us=3.07 p99_us=13.95
engine=leveldb phase=missing trial=4 ops=100000 wall_ms=79.37 ops_s=1259981.81 p50_us=0.53 p99_us=2.23
engine=kv phase=missing trial=4 ops=100000 wall_ms=26.32 ops_s=3799793.73 p50_us=0.08 p99_us=0.70
engine=kv phase=checkin trial=1 ops=1000 wall_ms=626.62 ops_s=1595.86 p50_us=520.36 p99_us=2803.55
engine=leveldb phase=checkin trial=1 ops=1000 wall_ms=570.26 ops_s=1753.58 p50_us=480.32 p99_us=2372.02
engine=leveldb phase=checkin trial=2 ops=1000 wall_ms=1111.07 ops_s=900.04 p50_us=639.18 p99_us=8016.63
engine=kv phase=checkin trial=2 ops=1000 wall_ms=1067.74 ops_s=936.56 p50_us=640.43 p99_us=8206.59
engine=kv phase=checkin trial=3 ops=1000 wall_ms=1219.15 ops_s=820.24 p50_us=712.48 p99_us=7710.88
engine=leveldb phase=checkin trial=3 ops=1000 wall_ms=805.42 ops_s=1241.60 p50_us=578.64 p99_us=4159.72
engine=leveldb phase=checkin trial=4 ops=1000 wall_ms=1316.45 ops_s=759.62 p50_us=755.39 p99_us=7405.51
engine=kv phase=checkin trial=4 ops=1000 wall_ms=671.18 ops_s=1489.91 p50_us=555.96 p99_us=3147.66
engine=kv reopen_ms=525.67
engine=kv verified_history=1000000
engine=kv verified_arrivals=4000 rejected_retries=4000
median engine=kv phase=history ops_s=150988.36 p50_us=4.80 p99_us=31.88
median engine=kv phase=recent ops_s=242067.11 p50_us=3.07 p99_us=12.95
median engine=kv phase=missing ops_s=4227525.60 p50_us=0.08 p99_us=0.61
median engine=kv phase=checkin ops_s=1213.23 p50_us=598.19 p99_us=5429.27
engine=leveldb reopen_ms=9.41
engine=leveldb verified_history=1000000
engine=leveldb verified_arrivals=4000 rejected_retries=4000
median engine=leveldb phase=history ops_s=428965.59 p50_us=1.90 p99_us=3.39
median engine=leveldb phase=recent ops_s=724750.08 p50_us=1.09 p99_us=1.87
median engine=leveldb phase=missing ops_s=1659885.47 p50_us=0.48 p99_us=2.02
median engine=leveldb phase=checkin ops_s=1070.82 p50_us=608.91 p99_us=5782.61
Comparison checks passed
```

### SSE4.2 · 10M historical rows

```text
leveldb=1.20 people=10000 sessions=1000 reads=100000 rounds=4 seed_mode=copy cache_bytes=1048576 buffer_bytes=16777216 sync=1 checksums=1 compression=0
engine=kv open_ms=6230.95
engine=leveldb open_ms=4.99
engine=kv phase=roster trial=1 ops=1000 wall_ms=2358.04 ops_s=424.08 p50_us=2067.88 p99_us=5758.15
engine=kv verified_history=10000000
engine=leveldb phase=roster trial=1 ops=1000 wall_ms=2765.83 ops_s=361.55 p50_us=2514.71 p99_us=6265.04
engine=leveldb verified_history=10000000
engine=kv phase=history trial=1 ops=100000 wall_ms=1006.89 ops_s=99315.45 p50_us=6.12 p99_us=64.72
engine=leveldb phase=history trial=1 ops=100000 wall_ms=399.30 ops_s=250436.78 p50_us=2.58 p99_us=7.61
engine=kv phase=recent trial=1 ops=100000 wall_ms=423.48 ops_s=236139.64 p50_us=3.17 p99_us=22.17
engine=leveldb phase=recent trial=1 ops=100000 wall_ms=167.84 ops_s=595791.43 p50_us=1.10 p99_us=1.92
engine=kv phase=missing trial=1 ops=100000 wall_ms=54.20 ops_s=1845146.42 p50_us=0.22 p99_us=1.33
engine=leveldb phase=missing trial=1 ops=100000 wall_ms=160.09 ops_s=624657.13 p50_us=0.98 p99_us=3.59
engine=leveldb phase=history trial=2 ops=100000 wall_ms=390.16 ops_s=256304.13 p50_us=2.69 p99_us=24.35
engine=kv phase=history trial=2 ops=100000 wall_ms=943.17 ops_s=106025.13 p50_us=6.26 p99_us=83.50
engine=leveldb phase=recent trial=2 ops=100000 wall_ms=153.77 ops_s=650312.61 p50_us=1.10 p99_us=2.11
engine=kv phase=recent trial=2 ops=100000 wall_ms=461.54 ops_s=216665.13 p50_us=3.25 p99_us=30.17
engine=leveldb phase=missing trial=2 ops=100000 wall_ms=125.77 ops_s=795087.77 p50_us=0.90 p99_us=2.75
engine=kv phase=missing trial=2 ops=100000 wall_ms=42.55 ops_s=2350164.89 p50_us=0.22 p99_us=1.05
engine=kv phase=history trial=3 ops=100000 wall_ms=917.05 ops_s=109045.84 p50_us=6.14 p99_us=64.00
engine=leveldb phase=history trial=3 ops=100000 wall_ms=291.48 ops_s=343080.04 p50_us=2.48 p99_us=4.84
engine=kv phase=recent trial=3 ops=100000 wall_ms=435.83 ops_s=229445.45 p50_us=3.21 p99_us=11.97
engine=leveldb phase=recent trial=3 ops=100000 wall_ms=148.31 ops_s=674272.42 p50_us=1.10 p99_us=1.84
engine=kv phase=missing trial=3 ops=100000 wall_ms=47.51 ops_s=2104653.65 p50_us=0.23 p99_us=1.18
engine=leveldb phase=missing trial=3 ops=100000 wall_ms=145.39 ops_s=687805.70 p50_us=0.91 p99_us=3.10
engine=leveldb phase=history trial=4 ops=100000 wall_ms=316.45 ops_s=316004.26 p50_us=2.53 p99_us=4.31
engine=kv phase=history trial=4 ops=100000 wall_ms=801.31 ops_s=124795.45 p50_us=5.74 p99_us=48.56
engine=leveldb phase=recent trial=4 ops=100000 wall_ms=154.72 ops_s=646334.60 p50_us=1.10 p99_us=1.84
engine=kv phase=recent trial=4 ops=100000 wall_ms=403.76 ops_s=247674.10 p50_us=3.15 p99_us=9.11
engine=leveldb phase=missing trial=4 ops=100000 wall_ms=111.67 ops_s=895460.83 p50_us=0.83 p99_us=2.65
engine=kv phase=missing trial=4 ops=100000 wall_ms=47.03 ops_s=2126130.03 p50_us=0.22 p99_us=1.17
engine=kv phase=checkin trial=1 ops=1000 wall_ms=536.75 ops_s=1863.05 p50_us=437.62 p99_us=2706.68
engine=leveldb phase=checkin trial=1 ops=1000 wall_ms=548.61 ops_s=1822.80 p50_us=463.19 p99_us=2562.71
engine=leveldb phase=checkin trial=2 ops=1000 wall_ms=528.44 ops_s=1892.35 p50_us=460.35 p99_us=2119.25
engine=kv phase=checkin trial=2 ops=1000 wall_ms=502.49 ops_s=1990.09 p50_us=443.02 p99_us=1989.69
engine=kv phase=checkin trial=3 ops=1000 wall_ms=502.67 ops_s=1989.39 p50_us=443.15 p99_us=2603.79
engine=leveldb phase=checkin trial=3 ops=1000 wall_ms=589.32 ops_s=1696.86 p50_us=497.92 p99_us=2683.23
engine=leveldb phase=checkin trial=4 ops=1000 wall_ms=515.71 ops_s=1939.09 p50_us=451.50 p99_us=2252.11
engine=kv phase=checkin trial=4 ops=1000 wall_ms=632.18 ops_s=1581.83 p50_us=459.23 p99_us=3879.16
engine=kv reopen_ms=6058.72
engine=kv verified_history=10000000
engine=kv verified_arrivals=4000 rejected_retries=4000
median engine=kv phase=history ops_s=107535.49 p50_us=6.13 p99_us=64.36
median engine=kv phase=recent ops_s=232792.54 p50_us=3.19 p99_us=17.07
median engine=kv phase=missing ops_s=2115391.84 p50_us=0.22 p99_us=1.18
median engine=kv phase=checkin ops_s=1926.22 p50_us=443.09 p99_us=2655.24
engine=leveldb reopen_ms=10.07
engine=leveldb verified_history=10000000
engine=leveldb verified_arrivals=4000 rejected_retries=4000
median engine=leveldb phase=history ops_s=286154.19 p50_us=2.56 p99_us=6.22
median engine=leveldb phase=recent ops_s=648323.60 p50_us=1.10 p99_us=1.88
median engine=leveldb phase=missing ops_s=741446.73 p50_us=0.91 p99_us=2.92
median engine=leveldb phase=checkin ops_s=1857.57 p50_us=461.77 p99_us=2407.41
Comparison checks passed
```

### Portable · 1M historical rows

```text
leveldb=1.20 people=10000 sessions=100 reads=100000 rounds=4 seed_mode=staged cache_bytes=1048576 buffer_bytes=16777216 sync=1 checksums=1 compression=0
seeding=kv
seeded_sessions=10
seeded_sessions=20
seeded_sessions=30
seeded_sessions=40
seeded_sessions=50
seeded_sessions=60
seeded_sessions=70
seeded_sessions=80
seeded_sessions=90
seeded_sessions=100
seeding=leveldb
seeded_sessions=10
seeded_sessions=20
seeded_sessions=30
seeded_sessions=40
seeded_sessions=50
seeded_sessions=60
seeded_sessions=70
seeded_sessions=80
seeded_sessions=90
seeded_sessions=100
engine=kv open_ms=513.87
engine=leveldb open_ms=5.13
engine=kv phase=roster trial=1 ops=100 wall_ms=239.47 ops_s=417.58 p50_us=2188.98 p99_us=4543.09
engine=kv verified_history=1000000
engine=leveldb phase=roster trial=1 ops=100 wall_ms=293.54 ops_s=340.67 p50_us=2637.74 p99_us=4858.36
engine=leveldb verified_history=1000000
engine=kv phase=history trial=1 ops=100000 wall_ms=554.59 ops_s=180314.64 p50_us=4.52 p99_us=21.53
engine=leveldb phase=history trial=1 ops=100000 wall_ms=548.87 ops_s=182193.88 p50_us=4.34 p99_us=26.28
engine=kv phase=recent trial=1 ops=100000 wall_ms=368.28 ops_s=271531.98 p50_us=3.06 p99_us=9.54
engine=leveldb phase=recent trial=1 ops=100000 wall_ms=446.86 ops_s=223781.69 p50_us=3.67 p99_us=7.63
engine=kv phase=missing trial=1 ops=100000 wall_ms=22.34 ops_s=4476882.54 p50_us=0.08 p99_us=0.57
engine=leveldb phase=missing trial=1 ops=100000 wall_ms=59.16 ops_s=1690351.42 p50_us=0.44 p99_us=4.30
engine=leveldb phase=history trial=2 ops=100000 wall_ms=500.46 ops_s=199816.74 p50_us=4.29 p99_us=18.96
engine=kv phase=history trial=2 ops=100000 wall_ms=530.62 ops_s=188458.71 p50_us=4.50 p99_us=22.67
engine=leveldb phase=recent trial=2 ops=100000 wall_ms=432.87 ops_s=231017.05 p50_us=3.66 p99_us=21.37
engine=kv phase=recent trial=2 ops=100000 wall_ms=392.21 ops_s=254963.81 p50_us=3.08 p99_us=16.10
engine=leveldb phase=missing trial=2 ops=100000 wall_ms=73.65 ops_s=1357691.38 p50_us=0.48 p99_us=4.48
engine=kv phase=missing trial=2 ops=100000 wall_ms=20.69 ops_s=4832971.77 p50_us=0.08 p99_us=0.59
engine=kv phase=history trial=3 ops=100000 wall_ms=582.70 ops_s=171613.43 p50_us=4.63 p99_us=26.06
engine=leveldb phase=history trial=3 ops=100000 wall_ms=547.27 ops_s=182725.21 p50_us=4.29 p99_us=18.06
engine=kv phase=recent trial=3 ops=100000 wall_ms=388.13 ops_s=257642.89 p50_us=3.06 p99_us=9.44
engine=leveldb phase=recent trial=3 ops=100000 wall_ms=440.00 ops_s=227270.39 p50_us=3.67 p99_us=6.97
engine=kv phase=missing trial=3 ops=100000 wall_ms=20.44 ops_s=4891784.67 p50_us=0.08 p99_us=0.55
engine=leveldb phase=missing trial=3 ops=100000 wall_ms=62.80 ops_s=1592281.38 p50_us=0.45 p99_us=4.36
engine=leveldb phase=history trial=4 ops=100000 wall_ms=499.71 ops_s=200115.53 p50_us=4.32 p99_us=21.30
engine=kv phase=history trial=4 ops=100000 wall_ms=562.89 ops_s=177655.55 p50_us=4.60 p99_us=25.01
engine=leveldb phase=recent trial=4 ops=100000 wall_ms=493.86 ops_s=202485.98 p50_us=3.71 p99_us=21.81
engine=kv phase=recent trial=4 ops=100000 wall_ms=388.42 ops_s=257451.73 p50_us=3.04 p99_us=8.31
engine=leveldb phase=missing trial=4 ops=100000 wall_ms=61.00 ops_s=1639286.65 p50_us=0.45 p99_us=4.37
engine=kv phase=missing trial=4 ops=100000 wall_ms=18.66 ops_s=5359230.56 p50_us=0.08 p99_us=0.54
engine=kv phase=checkin trial=1 ops=1000 wall_ms=1235.90 ops_s=809.13 p50_us=1078.12 p99_us=4906.68
engine=leveldb phase=checkin trial=1 ops=1000 wall_ms=1197.44 ops_s=835.11 p50_us=913.41 p99_us=4328.83
engine=leveldb phase=checkin trial=2 ops=1000 wall_ms=952.83 ops_s=1049.51 p50_us=861.41 p99_us=3009.90
engine=kv phase=checkin trial=2 ops=1000 wall_ms=881.29 ops_s=1134.70 p50_us=798.92 p99_us=2632.84
engine=kv phase=checkin trial=3 ops=1000 wall_ms=937.17 ops_s=1067.04 p50_us=765.67 p99_us=3673.12
engine=leveldb phase=checkin trial=3 ops=1000 wall_ms=910.59 ops_s=1098.19 p50_us=821.37 p99_us=2663.63
engine=leveldb phase=checkin trial=4 ops=1000 wall_ms=977.82 ops_s=1022.69 p50_us=837.08 p99_us=3124.88
engine=kv phase=checkin trial=4 ops=1000 wall_ms=904.77 ops_s=1105.25 p50_us=806.29 p99_us=2790.39
engine=kv reopen_ms=474.58
engine=kv verified_history=1000000
engine=kv verified_arrivals=4000 rejected_retries=4000
median engine=kv phase=history ops_s=178985.10 p50_us=4.56 p99_us=23.84
median engine=kv phase=recent ops_s=257547.31 p50_us=3.06 p99_us=9.49
median engine=kv phase=missing ops_s=4862378.22 p50_us=0.08 p99_us=0.56
median engine=kv phase=checkin ops_s=1086.15 p50_us=802.61 p99_us=3231.76
engine=leveldb reopen_ms=9.72
engine=leveldb verified_history=1000000
engine=leveldb verified_arrivals=4000 rejected_retries=4000
median engine=leveldb phase=history ops_s=191270.97 p50_us=4.30 p99_us=20.13
median engine=leveldb phase=recent ops_s=225526.04 p50_us=3.67 p99_us=14.50
median engine=leveldb phase=missing ops_s=1615784.01 p50_us=0.45 p99_us=4.36
median engine=leveldb phase=checkin ops_s=1036.10 p50_us=849.24 p99_us=3067.39
Comparison checks passed
```

### Portable · 10M historical rows

```text
leveldb=1.20 people=10000 sessions=1000 reads=100000 rounds=4 seed_mode=staged cache_bytes=1048576 buffer_bytes=16777216 sync=1 checksums=1 compression=0
seeding=kv
seeded_sessions=100
seeded_sessions=200
seeded_sessions=300
seeded_sessions=400
seeded_sessions=500
seeded_sessions=600
seeded_sessions=700
seeded_sessions=800
seeded_sessions=900
seeded_sessions=1000
seeding=leveldb
seeded_sessions=100
seeded_sessions=200
seeded_sessions=300
seeded_sessions=400
seeded_sessions=500
seeded_sessions=600
seeded_sessions=700
seeded_sessions=800
seeded_sessions=900
seeded_sessions=1000
engine=kv open_ms=6633.46
engine=leveldb open_ms=4.83
engine=kv phase=roster trial=1 ops=1000 wall_ms=2644.73 ops_s=378.11 p50_us=2375.46 p99_us=6684.55
engine=kv verified_history=10000000
engine=leveldb phase=roster trial=1 ops=1000 wall_ms=3236.81 ops_s=308.95 p50_us=2932.28 p99_us=6220.40
engine=leveldb verified_history=10000000
engine=kv phase=history trial=1 ops=100000 wall_ms=756.91 ops_s=132115.34 p50_us=5.44 p99_us=65.80
engine=leveldb phase=history trial=1 ops=100000 wall_ms=704.63 ops_s=141919.00 p50_us=4.96 p99_us=58.11
engine=kv phase=recent trial=1 ops=100000 wall_ms=464.34 ops_s=215358.49 p50_us=3.16 p99_us=21.76
engine=leveldb phase=recent trial=1 ops=100000 wall_ms=559.38 ops_s=178767.80 p50_us=3.70 p99_us=51.80
engine=kv phase=missing trial=1 ops=100000 wall_ms=67.66 ops_s=1477962.84 p50_us=0.23 p99_us=2.79
engine=leveldb phase=missing trial=1 ops=100000 wall_ms=152.54 ops_s=655584.23 p50_us=0.89 p99_us=5.43
engine=leveldb phase=history trial=2 ops=100000 wall_ms=1016.32 ops_s=98394.52 p50_us=5.12 p99_us=68.13
engine=kv phase=history trial=2 ops=100000 wall_ms=1250.93 ops_s=79940.41 p50_us=5.94 p99_us=102.81
engine=leveldb phase=recent trial=2 ops=100000 wall_ms=1050.14 ops_s=95224.98 p50_us=3.72 p99_us=46.19
engine=kv phase=recent trial=2 ops=100000 wall_ms=752.01 ops_s=132976.21 p50_us=3.42 p99_us=35.08
engine=leveldb phase=missing trial=2 ops=100000 wall_ms=250.84 ops_s=398661.13 p50_us=0.97 p99_us=5.91
engine=kv phase=missing trial=2 ops=100000 wall_ms=96.55 ops_s=1035762.59 p50_us=0.23 p99_us=5.69
engine=kv phase=history trial=3 ops=100000 wall_ms=1398.34 ops_s=71513.61 p50_us=6.24 p99_us=126.17
engine=leveldb phase=history trial=3 ops=100000 wall_ms=1010.17 ops_s=98992.95 p50_us=5.13 p99_us=64.58
engine=kv phase=recent trial=3 ops=100000 wall_ms=528.89 ops_s=189075.03 p50_us=3.21 p99_us=48.85
engine=leveldb phase=recent trial=3 ops=100000 wall_ms=660.69 ops_s=151356.37 p50_us=3.69 p99_us=57.33
engine=kv phase=missing trial=3 ops=100000 wall_ms=74.13 ops_s=1349055.40 p50_us=0.23 p99_us=2.35
engine=leveldb phase=missing trial=3 ops=100000 wall_ms=194.24 ops_s=514827.53 p50_us=0.98 p99_us=5.57
engine=leveldb phase=history trial=4 ops=100000 wall_ms=857.34 ops_s=116640.03 p50_us=5.21 p99_us=72.57
engine=kv phase=history trial=4 ops=100000 wall_ms=1119.81 ops_s=89301.06 p50_us=6.22 p99_us=100.28
engine=leveldb phase=recent trial=4 ops=100000 wall_ms=607.45 ops_s=164623.19 p50_us=3.69 p99_us=49.09
engine=kv phase=recent trial=4 ops=100000 wall_ms=542.77 ops_s=184241.19 p50_us=3.25 p99_us=49.60
engine=leveldb phase=missing trial=4 ops=100000 wall_ms=192.58 ops_s=519260.67 p50_us=1.00 p99_us=5.82
engine=kv phase=missing trial=4 ops=100000 wall_ms=58.51 ops_s=1709008.87 p50_us=0.22 p99_us=2.53
engine=kv phase=checkin trial=1 ops=1000 wall_ms=1372.48 ops_s=728.61 p50_us=1189.66 p99_us=3923.64
engine=leveldb phase=checkin trial=1 ops=1000 wall_ms=1346.37 ops_s=742.74 p50_us=1154.47 p99_us=4349.77
engine=leveldb phase=checkin trial=2 ops=1000 wall_ms=881.48 ops_s=1134.46 p50_us=669.10 p99_us=3433.97
engine=kv phase=checkin trial=2 ops=1000 wall_ms=535.99 ops_s=1865.69 p50_us=487.52 p99_us=1579.63
engine=kv phase=checkin trial=3 ops=1000 wall_ms=798.58 ops_s=1252.23 p50_us=569.51 p99_us=2927.92
engine=leveldb phase=checkin trial=3 ops=1000 wall_ms=1138.81 ops_s=878.11 p50_us=726.75 p99_us=6675.60
engine=leveldb phase=checkin trial=4 ops=1000 wall_ms=911.96 ops_s=1096.54 p50_us=609.43 p99_us=3839.26
engine=kv phase=checkin trial=4 ops=1000 wall_ms=661.01 ops_s=1512.83 p50_us=539.16 p99_us=2686.35
engine=kv reopen_ms=6448.33
engine=kv verified_history=10000000
engine=kv verified_arrivals=4000 rejected_retries=4000
median engine=kv phase=history ops_s=84620.73 p50_us=6.08 p99_us=101.54
median engine=kv phase=recent ops_s=186658.11 p50_us=3.23 p99_us=41.97
median engine=kv phase=missing ops_s=1413509.12 p50_us=0.23 p99_us=2.66
median engine=kv phase=checkin ops_s=1382.53 p50_us=554.33 p99_us=2807.14
engine=leveldb reopen_ms=10.62
engine=leveldb verified_history=10000000
engine=leveldb verified_arrivals=4000 rejected_retries=4000
median engine=leveldb phase=history ops_s=107816.49 p50_us=5.12 p99_us=66.36
median engine=leveldb phase=recent ops_s=157989.78 p50_us=3.69 p99_us=50.44
median engine=leveldb phase=missing ops_s=517044.10 p50_us=0.98 p99_us=5.69
median engine=leveldb phase=checkin ops_s=987.33 p50_us=697.92 p99_us=4094.51
Comparison checks passed
```
