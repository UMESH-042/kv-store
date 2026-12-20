# Benchmark results

## Recorded Windows run

The following results were captured from the project owner's VS Code PowerShell terminal on 20 December 2026. The engine revision was `87fbc75`. The local build completed with MSVC from Visual Studio 2019 (developer command prompt v16.11.24). The benchmark was compiled with /O2, and the automated tests returned exit code 0. The associated Windows and Linux GitHub Actions workflow also succeeded. Hardware model and background load were not recorded.

### Workload

- Initial data: 2,000 unique records with 128-byte values, plus 500 random updates.
- Read trace: 10,000 point lookups per configuration, using a fixed seed of 42 (75% hot existing keys and 25% missing keys).
- 64 KiB WAL flush threshold; individual write calls synchronize the WAL.
- 1 MiB LRU payload budget in the cache-enabled phase.
- Each read phase opens the database separately. Timed phases exclude startup reconstruction. OS page-cache state was not controlled.
- Each result and every final key were verified by the benchmark.

### Measured throughput and latency

| Phase | Operations | Wall time (ms) | Operations/s | p50 (µs) | p95 (µs) | p99 (µs) |
|---|---:|---:|---:|---:|---:|---:|
| Insert | 2,000 | 1,931.35 | 1,035.54 | 903.00 | 1,168.30 | 1,321.80 |
| Update | 500 | 678.10 | 737.36 | 916.80 | 1,182.10 | 1,317.30 |
| Read, cache disabled | 10,000 | 40.94 | 244,247.96 | 3.90 | 8.50 | 10.20 |
| Read, LRU enabled | 10,000 | 24.87 | 402,123.21 | 1.70 | 6.30 | 7.60 |

### Read path

| Metric | Cache disabled | LRU enabled |
|---|---:|---:|
| Active runs | 4 | 4 |
| Physical records including versions | 2,466 | 2,466 |
| Sparse index entries | 100 | 100 |
| Bloom negatives | 27,799 | 27,799 |
| Logical block reads | 7,577 | 34 |
| Cache hits | 0 | 7,543 |
| Cache bytes | 0 | 133,510 |

In this single run, logical block loads fell by 99.55%, and timed read throughput was 1.65 times the no-cache phase. These are workload-specific observations; logical block loads are an engine counter and do not measure physical device reads. A separate Linux validation run also reduced block loads, but did not show an elapsed throughput improvement. CPU overhead, timing noise, data distribution and the OS cache influence results.

### Write amplification and compaction

| Phase | WAL bytes | SSTable bytes generated | Manifest bytes | Engine write amplification |
|---|---:|---:|---:|---:|
| Insert | 316,000 | 316,000 | 120 | 2.23× |
| Update | 79,000 | 139,040 | 500 | 3.08× |

Engine write amplification is the sum of encoded WAL, SSTable and manifest bytes written divided by user payload bytes during that phase. Manual compaction phases are reported separately. Active sorted-file bytes after updates were 389,628; full compaction reduced them to 316,000 (18.90%). Base and final manual compactions took 24.95 ms and 25.18 ms, respectively.

## Reproduce

Use a new directory for every run.

```powershell
.\build.cmd
$db = "build\bench-" + (Get-Date -Format "yyyyMMddHHmmss")
.\build\bench.exe $db 2000 10000 128
```

Linux:

```bash
make all test
./build/bench "build/bench-$(date +%s)" 2000 10000 128
```

Repeat with several fresh directories to estimate run-to-run variability. Record CPU, storage medium, compiler version and flags for comparisons. To make broader claims, test larger datasets and more workload distributions and account for OS caching.

Full captured output:

```text
records=2000 read_ops=10000 value_bytes=128 flush_threshold=65536 seed=42
phase=insert ops=2000 wall_ms=1931.35 ops_per_sec=1035.54 p50_us=903.00 p95_us=1168.30 p99_us=1321.80
  payload_bytes=284000 wal_bytes=316000 sstable_bytes=316000 manifest_bytes=120 flushes=5 compactions=0 merged_runs=0 active_sstable_bytes=316000 engine_write_amplification=2.23
phase=base_compaction wall_ms=24.95
  payload_bytes=0 wal_bytes=0 sstable_bytes=316000 manifest_bytes=16 flushes=0 compactions=1 merged_runs=5 active_sstable_bytes=316000
phase=update ops=500 wall_ms=678.10 ops_per_sec=737.36 p50_us=916.80 p95_us=1182.10 p99_us=1317.30
  payload_bytes=71000 wal_bytes=79000 sstable_bytes=139040 manifest_bytes=500 flushes=14 compactions=2 merged_runs=13 active_sstable_bytes=389628 engine_write_amplification=3.08
phase=read_no_cache ops=10000 wall_ms=40.94 ops_per_sec=244247.96 p50_us=3.90 p95_us=8.50 p99_us=10.20
  runs=4 records=2466 index_entries=100 bloom_negatives=27799 block_reads=7577 cache_hits=0 cache_misses=7577 cache_evictions=0 cache_bytes=0
phase=read_lru ops=10000 wall_ms=24.87 ops_per_sec=402123.21 p50_us=1.70 p95_us=6.30 p99_us=7.60
  runs=4 records=2466 index_entries=100 bloom_negatives=27799 block_reads=34 cache_hits=7543 cache_misses=34 cache_evictions=0 cache_bytes=133510
phase=final_compaction wall_ms=25.18
  payload_bytes=0 wal_bytes=0 sstable_bytes=316000 manifest_bytes=16 flushes=0 compactions=1 merged_runs=4 active_sstable_bytes=316000
Benchmark verification passed; database kept at build\bench-20261220231527
```
