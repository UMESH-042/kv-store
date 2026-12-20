# Attendance on KV-Store

Can we record a trainee's first check-in, ignore a retry and retrieve an entire session quickly? This experiment uses a single C++17 process, one application thread, synthetic IDs and the existing embedded storage engine. It models a training centre. It uses no real employee data or proprietary implementation details.

## Windows results · 1 million historical records

A native Windows run on 21 December 2026 used the Visual Studio 2019 build script, C++17 and MSVC /O2. The generator wrote 10,000 trainees × 100 sessions directly to the test directory, then flushed and closed the store. All 1,000,000 historical keys and values passed verification. The three active sorted tables occupied 39,650,000 bytes. The 1 MiB engine cache remained enabled throughout the read trials.

| Successful point lookups | Across 100 sessions | Within session 100 |
|---|---:|---:|
| Queries across three trials | 300,000 | 300,000 |
| Median throughput | 70,421/s | 139,080/s |
| Median of trial p50 latencies | 13.3 µs | 7.0 µs |
| Median of trial p95 latencies | 24.6 µs | 13.4 µs |
| Median of trial p99 latencies | 35.6 µs | 15.8 µs |
| Engine cache hits | 7,981 (2.66%) | 299,709 (99.90%) |
| Engine block loads | 292,019 | 291 |

**Why the difference?** The historical data spans 39.65 MB. One session occupies about 397 KB, small enough to fit in the engine cache. Lookups within the last session achieved 1.97× the throughput of random lookups across history. An engine block load may still hit the operating system's file cache. The two workloads use different query distributions, so this ratio cannot isolate the effect of enabling the cache.

**Reading a roster.** Across 100 scans, returning all 10,000 entries for one session took 3.45 ms at the median and 3.92 ms at p99. This measures the in-process scan through materializing the result. JSON serialization, network transfer and rendering would add time.

**Checking in.** One writer recorded 1,000 new arrivals for session 101 in 927.93 ms (1,078/s, p99 of 1.31 ms). Each operation checked the key before writing and synchronized the log. The 1,000 retries added zero log bytes. All first timestamps survived a clean close and reopen. A concurrent check-then-write race would require separate testing and an atomic operation or serialized writer.

**Serving requests.** Opening the store took 2.93 s. Reopening with 46,000 bytes of log entries took 3.12 s. Both opens include rebuilding indexes. Their difference does not isolate log replay time. Keep the database open across requests to avoid paying the startup cost for every lookup.

The direct Windows run and the staged Linux runs have different environments. Their cache hit and miss counts matched across all six 1-million-row read trials. Their timings cannot establish a general speed difference between operating systems. The measured write rate covers the 1,000 new arrivals only. The program did not time initial generation of the million records.

## Linux results

One Linux x86-64 VM, AMD EPYC 9V74 as reported by the host, GCC 14.2.0 with -O2, ext4 virtual disk. Historical rows have a 17-byte key and a 4–7 byte value. Both datasets fit in system memory. The engine has a 1 MiB block cache and a 16 MiB flush threshold.

| Measurement | 1 million historical rows | 10 million historical rows |
|---|---:|---:|
| Trainees × sessions | 10,000 × 100 | 10,000 × 1,000 |
| Active table bytes before check-ins | 39,650,000 | 396,500,000 |
| Open and rebuild indexes | 0.56 s | 5.54 s |
| Random successful lookups across history | 167,787/s | 120,129/s |
| Random lookups within the last historical session | 237,250/s | 217,223/s |
| History lookup p99 | 38.90 µs | 62.18 µs |
| Last session lookup p99 | 17.52 µs | 26.51 µs |
| Median scan of a 10,000-person roster | 2.42 ms | 2.36 ms |
| New check-ins per second, single writer | 561 | 846 |
| New check-in p99 | 6.06 ms | 4.43 ms |
| Reopen with 1,000 new check-ins in the log | 0.59 s | 5.72 s |

Each read figure is the median of three trials of 100,000 successful point lookups per pattern. Each p99 is the time within which 99% of operations finished in a trial. The table reports the median of those trial percentiles. Open, roster and write phases ran once per dataset. The write rates vary with storage conditions. The larger dataset's faster check-in result does **not** establish a scaling trend.

**What changes with scale?** A tenfold increase in rows multiplied startup time by about ten. The engine rebuilds its indexes and Bloom filters when opening the database. Keep one engine instance open to serve requests. Launching a command-line process per request would repeatedly pay that cost. A single last-session roster occupies about 397 KB and fits in the engine cache. In the 10 million run the last-session workload saw 99.90% cache hits, compared with 0.27% across history. A miss can still be served by the operating system's file cache.

## Windows walkthrough

Open the project folder in VS Code, select Terminal → New Terminal and choose PowerShell. The patch adds an optimized attendance executable to the existing build. Run these commands from the folder containing the build script.

```powershell
Set-Location 'D:\kv-store-windows\kv-store'
.\build.cmd
if ($LASTEXITCODE -ne 0) { throw 'Build or engine tests failed' }
$db = "build\attendance-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\build\attendance.exe $db 100 5 1000
if ($LASTEXITCODE -ne 0) { throw 'Attendance checks failed' }
```

The numbers mean 100 trainees, 5 historical sessions and 1,000 lookups per pattern per trial. The program adds session 6, checks 100 retries and reopens the store. Look for **Attendance checks passed**. Now use the ordinary database CLI to inspect the result.

```powershell
.\build\kv.exe $db get 'att:000006:000042'
(.\build\kv.exe $db scan 'att:000006:').Count
.\build\kv.exe $db stats
```

Expect **present@09:00** and a count of **100**. The table record count covers the 500 historical rows. The latest 100 check-ins are in the write-ahead log until a flush. Check-ins use fixed illustrative times.

For a larger direct run, use a fresh directory. A million synchronized writes can take tens of minutes or longer. Start small and keep the machine plugged in. No WSL or RAM disk is required. The program refuses existing database directories and retains all its output.

```powershell
$db = "build\attendance-1m-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\build\attendance.exe $db 10000 100 100000 | Tee-Object -FilePath "$db.txt"
if ($LASTEXITCODE -ne 0) { throw 'Attendance checks failed' }
```

Use 1,000 sessions for 10 million rows only if you have time and disk space. Allow room for temporary files during compaction. At 1 ms per sync, 10 million syncs alone would take about 2 hours 47 minutes. Keep the generated database under the ignored build folder.

## What to draw on a whiteboard

1. **Pick the query first.** For session 6 and trainee 42, use key `att:000006:000042`. An exact lookup answers one person's status. A prefix scan of `att:000006:` returns the roster in trainee order. A person's history across sessions is expensive with this ordering. Adding a second index would require a plan to keep both copies consistent after a crash.
2. **Separate an absence from an unknown ID.** Historical values are present, late or absent. A missing key means there is no record. A real application would need enrolment and session-closing rules before assigning an absence.
3. **Trace a check-in.** The application looks up the ID first. If missing, it writes the first timestamp. The engine appends and synchronizes the log, then updates the in-memory map. A retry at 09:15 must preserve 09:00. This works here because one application thread processes arrivals in order. Two concurrent callers could both observe a missing key. A real multi-writer design needs an atomic insert-if-absent or a single writer queue.
4. **Trace a restart.** Reconstruct the table indexes and replay the log. The test verifies every new timestamp after a clean close and reopen. Abrupt-exit tests are part of the separate engine test suite. This workload alone establishes no power-loss guarantee, multi-key transaction support or high availability.
5. **Explain the bottleneck.** Reads and check-ins have different costs. Consider sharing a log sync across a group of waiting writes. Acknowledge the group only after successful synchronization. Test crash recovery, duplicate races and tail latency before claiming any improvement.

## Reproduce the Linux measurements

The first three numeric arguments specify trainees, historical sessions and reads per trial. All directories must be fresh and their parents must exist. An optional final directory selects staged generation. On the measurement VM /tmp was memory-backed. Each historical row went through KVStore::put there. The generator flushed and closed the database, then copied the SSTables and manifest to the ext4 destination. The database was reopened on that destination before measurement. Historical generation and file copying are excluded from reported rates. Both directory trees remain after each run.

```bash
make build/attendance
./build/attendance build/att-million 10000 100 100000 /tmp/kv-att-mil-2847
./build/attendance build/attendance-10m 10000 1000 100000 /tmp/kv-att-10m-2847
```

The workload first verifies every historical key and value by scanning each session. It also checks an unknown ID per session. Historical statuses follow a deterministic 85% present, 10% late and 5% absent pattern for the 10,000-person runs. Each trial uses a seeded Mersenne Twister (42, 43 or 44) and samples IDs with replacement. The cache persists across phases. All-session reads precede last-session reads in each trial.

Read throughput includes timers, the loop and answer checking. Queries are generated ahead of timing. Lookup latencies measure the get call. Roster timings include materializing the returned map and exclude answer checking. New check-in throughput includes key construction and the read-before-write operation. The 1,000 new writes use one real log sync each on the destination filesystem, all below the flush threshold. Retries and restart verification are separate. No network, authentication, concurrent clients, cold-disk reads or sustained write compaction are measured. These numbers do not measure web requests or simultaneous users.

## Why keep C++ for now?

In a separate small Linux diagnostic, the 1,000 new check-ins took 1,020.92 ms. The 1,000 calls to fsync inside that phase took 1,005.41 ms combined, about **98.5%**. The profiling wrapper calls the real fsync and adds logging overhead. The proportion applies to that diagnostic only. Changing languages does not remove the log synchronization requirement. No Rust implementation was tested.

To reproduce the diagnostic, link the optional timing wrapper with GNU ld and sum the calls between the final read phase and the new check-in report.

```bash
g++ -std=c++17 -O2 -Iinclude -pthread src/attendance.cpp src/kv_store.cpp tools/time_fsync.cpp -Wl,--wrap=fsync -o build/profile
./build/profile build/attendance-profile 1000 1 1000 >build/profile.log 2>&1
awk '/^phase=last_session/{n=0; ns=0} /^fsync_ns=/{n++; ns+=substr($0,10)} /^phase=new_checkin/{print $0; print "calls=" n, "total_ms=" ns/1e6, "share=" 100*ns/1e6/substr($3,9) "%"}' build/profile.log
```

## Raw results

### Windows · 1 million rows

```text
history=1000000 trainees=10000 sessions=100 reads_per_trial=100000 trials=3 cache_bytes=1048576 flush_bytes=16777216 seed_mode=direct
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
open_ms=2928.29 runs=3 active_bytes=39650000
phase=roster_scan_only ops=100 wall_ms=350.69 ops_per_sec=285.15 p50_us=3451.20 p95_us=3868.60 p99_us=3916.90
verified_history=1000000
trial=1 seed=42
phase=all_sessions ops=100000 wall_ms=1366.76 ops_per_sec=73165.62 p50_us=12.90 p95_us=23.40 p99_us=32.80
  hits=2683 misses=97317 block_reads=97317
phase=last_session ops=100000 wall_ms=719.01 ops_per_sec=139080.39 p50_us=7.00 p95_us=13.40 p99_us=15.80
  hits=99904 misses=96 block_reads=96
trial=2 seed=43
phase=all_sessions ops=100000 wall_ms=1496.59 ops_per_sec=66818.35 p50_us=14.00 p95_us=26.60 p99_us=38.50
  hits=2652 misses=97348 block_reads=97348
phase=last_session ops=100000 wall_ms=826.57 ops_per_sec=120981.22 p50_us=8.00 p95_us=16.30 p99_us=18.50
  hits=99903 misses=97 block_reads=97
trial=3 seed=44
phase=all_sessions ops=100000 wall_ms=1420.02 ops_per_sec=70421.43 p50_us=13.30 p95_us=24.60 p99_us=35.60
  hits=2646 misses=97354 block_reads=97354
phase=last_session ops=100000 wall_ms=712.77 ops_per_sec=140297.65 p50_us=7.00 p95_us=13.40 p99_us=15.50
  hits=99902 misses=98 block_reads=98
phase=new_checkin ops=1000 wall_ms=927.93 ops_per_sec=1077.67 p50_us=885.80 p95_us=1167.00 p99_us=1306.10
ignored_retries=1000 log_bytes=46000
reopen_ms=3122.25
verified_after_reopen=1000
Attendance checks passed
```

### Linux · 1 million and 10 million rows

```text
history=1000000 trainees=10000 sessions=100 reads_per_trial=100000 trials=3 cache_bytes=1048576 flush_bytes=16777216 seed_mode=staged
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
open_ms=557.63 runs=3 active_bytes=39650000
phase=roster_scan_only ops=100 wall_ms=267.62 ops_per_sec=373.66 p50_us=2416.71 p95_us=4348.99 p99_us=5331.62
verified_history=1000000
trial=1 seed=42
phase=all_sessions ops=100000 wall_ms=595.99 ops_per_sec=167787.24 p50_us=4.53 p95_us=7.23 p99_us=43.11
  hits=2683 misses=97317 block_reads=97317
phase=last_session ops=100000 wall_ms=421.50 ops_per_sec=237250.39 p50_us=2.96 p95_us=5.38 p99_us=14.12
  hits=99904 misses=96 block_reads=96
trial=2 seed=43
phase=all_sessions ops=100000 wall_ms=564.65 ops_per_sec=177101.04 p50_us=4.40 p95_us=7.04 p99_us=26.20
  hits=2652 misses=97348 block_reads=97348
phase=last_session ops=100000 wall_ms=449.71 ops_per_sec=222364.78 p50_us=2.98 p95_us=5.43 p99_us=17.52
  hits=99903 misses=97 block_reads=97
trial=3 seed=44
phase=all_sessions ops=100000 wall_ms=675.82 ops_per_sec=147967.30 p50_us=4.63 p95_us=7.44 p99_us=38.90
  hits=2646 misses=97354 block_reads=97354
phase=last_session ops=100000 wall_ms=417.16 ops_per_sec=239714.10 p50_us=2.97 p95_us=5.41 p99_us=22.87
  hits=99902 misses=98 block_reads=98
phase=new_checkin ops=1000 wall_ms=1781.96 ops_per_sec=561.18 p50_us=1427.71 p95_us=3775.96 p99_us=6056.68
ignored_retries=1000 log_bytes=46000
reopen_ms=585.33
verified_after_reopen=1000
Attendance checks passed
```

```text
history=10000000 trainees=10000 sessions=1000 reads_per_trial=100000 trials=3 cache_bytes=1048576 flush_bytes=16777216 seed_mode=staged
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
open_ms=5543.26 runs=3 active_bytes=396500000
phase=roster_scan_only ops=1000 wall_ms=2709.34 ops_per_sec=369.09 p50_us=2361.92 p95_us=4386.43 p99_us=6499.24
verified_history=10000000
trial=1 seed=42
phase=all_sessions ops=100000 wall_ms=897.36 ops_per_sec=111437.55 p50_us=5.78 p95_us=8.99 p99_us=66.27
  hits=258 misses=99742 block_reads=99742
phase=last_session ops=100000 wall_ms=460.36 ops_per_sec=217223.01 p50_us=3.10 p95_us=5.51 p99_us=26.51
  hits=99902 misses=98 block_reads=98
trial=2 seed=43
phase=all_sessions ops=100000 wall_ms=803.71 ops_per_sec=124423.67 p50_us=5.62 p95_us=8.68 p99_us=60.14
  hits=265 misses=99735 block_reads=99735
phase=last_session ops=100000 wall_ms=448.40 ops_per_sec=223013.84 p50_us=3.10 p95_us=5.51 p99_us=23.75
  hits=99902 misses=98 block_reads=98
trial=3 seed=44
phase=all_sessions ops=100000 wall_ms=832.44 ops_per_sec=120129.16 p50_us=5.71 p95_us=8.81 p99_us=62.18
  hits=279 misses=99721 block_reads=99721
phase=last_session ops=100000 wall_ms=511.62 ops_per_sec=195459.38 p50_us=3.12 p95_us=5.57 p99_us=45.63
  hits=99902 misses=98 block_reads=98
phase=new_checkin ops=1000 wall_ms=1181.71 ops_per_sec=846.23 p50_us=963.40 p95_us=2439.19 p99_us=4428.36
ignored_retries=1000 log_bytes=46000
reopen_ms=5720.17
verified_after_reopen=1000
Attendance checks passed
```
