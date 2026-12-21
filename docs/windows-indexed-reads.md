# Windows benchmark with one million attendance records

KV-Store handled **586,035 random successful lookups/s** across 100 sessions, up from 76,690 before indexing. LevelDB 1.23 handled 357,886/s in the paired run. KV-Store led in all four trials of each point-read pattern. Check-in throughput was close. LevelDB opened faster.

[Offline benchmark explorer](benchmark.html) · [Per-trial measurements for both runs](windows-indexed-reads.csv) · [Index design and separate Linux measurements](indexed-reads.md) · [Benchmark code](../tools/compare.cpp)

## Throughput

One caller used both embedded engines on Windows. The baseline and indexed builds ran separately. Each run included its own LevelDB control. The last column compares the two engines in the indexed run.

| Operations per second | Original KV | LevelDB with original | Indexed KV | LevelDB with indexed | Indexed KV / paired LevelDB |
|---|---:|---:|---:|---:|---:|
| Random hits across all sessions | 76,689.78 | 355,229.72 | 586,035.04 | 357,886.19 | 1.64× |
| Hits in the latest session | 144,242.36 | 440,917.23 | 2,133,330.77 | 442,887.26 | 4.82× |
| Guaranteed missing keys | 3,076,256.07 | 1,168,486.12 | 5,579,755.73 | 1,188,631.20 | 4.69× |
| Synchronous check-ins | 1,115.94 | 1,101.25 | 1,116.51 | 1,107.96 | 1.01× |

Compared with its own baseline, KV-Store delivered 7.64× the throughput on random hits, 14.79× on latest-session hits and 1.81× on misses. The latest session contains just 10,000 distinct keys. Its higher locality makes it a different workload from sampling the entire million. The 0.77% check-in difference between engines is small relative to trial variation.

## Latency and startup

Each cell in the first table gives **p50 / p99** in microseconds. For each measure the benchmark takes the median of four trial values. A trial's p99 is the time within which 99% of its operations finished. The timer has limited precision for sub-microsecond operations.

| Operation | Original KV | LevelDB with original | Indexed KV | LevelDB with indexed |
|---|---:|---:|---:|---:|
| Random hit | 12.60 / 28.90 | 2.70 / 4.60 | 1.60 / 3.45 | 2.70 / 4.60 |
| Latest-session hit | 6.75 / 14.15 | 2.20 / 4.00 | 0.40 / 0.90 | 2.20 / 4.00 |
| Missing key | 0.15 / 0.70 | 0.70 / 2.70 | 0.10 / 0.50 | 0.70 / 2.70 |
| Check-in | 876.60 / 1,242.30 | 887.90 / 1,279.65 | 875.05 / 1,255.55 | 882.15 / 1,258.35 |

| Single observations (ms) | Original KV | LevelDB with original | Indexed KV | LevelDB with indexed |
|---|---:|---:|---:|---:|
| Initial open after seeding and compaction | 2,953.62 | 19.86 | 100.34 | 13.71 |
| Total time scanning 100 rosters | 329.39 | 379.15 | 335.53 | 373.66 |
| Reopen after 4,000 new arrivals | 2,926.08 | 29.45 | 121.58 | 27.31 |

KV-Store's initial open improved by 29.44×, yet still took 7.32× as long as LevelDB. KV-Store validates every record and reconstructs indexes and Bloom filters at open. Reopening took 4.45× as long as LevelDB. Both observations include effects of OS caching. Each engine performed one timed pass over the rosters. Indexed KV-Store finished the pass sooner, but its p99 per roster was higher (4.71 vs 3.99 ms).

## Memory and correctness

The indexed run reported 3,208,744 bytes of lookup index capacity (3.06 MiB), 1,250,048 bytes of Bloom filters (1.19 MiB), 39,650,000 bytes of virtual file mappings and 961,203 point record decodes before reopening. Both engines had a 1 MiB block cache setting. The index and filters use additional memory. Mapped bytes describe virtual address ranges. Total resident memory was unmeasured.

Each engine verified all 1,000,000 historical records before the point tests and again after a clean reopen. Each processed 4,000 new arrivals, rejected 4,000 retries and preserved the original timestamps. Both runs printed `Comparison checks passed`. The indexed command exited with code 0. A single caller performed each check-in as a lookup followed by a synchronous write if absent. Concurrent duplicate prevention and power-loss recovery require separate tests.

## Reproduce the indexed run

Use VS Code PowerShell at the repository root. This run used MSYS2 UCRT64 g++ 16.2.0 with C++17, -O2 and -DNDEBUG, and the mingw-w64-ucrt-x86_64-leveldb 1.23-3 package. See [setup instructions](leveldb-comparison.md). Direct seeding of both stores can take tens of minutes. Use a fresh directory.

```powershell
$run = "build\indexed-1m-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\compare.cmd $run 10000 100 100000 | Tee-Object -FilePath "$run.txt"
if ($LASTEXITCODE -ne 0) { throw 'Comparison failed' }
Get-Content "$run.txt" | Select-String 'median|open_ms|verified|lookup_index_bytes|passed'
```

- Each engine generated 10,000 trainees × 100 sessions through its write API, compacted and closed. The timed phases exclude seeding. The write buffer setting was 16 MiB, checksums and synchronous writes were enabled, and compression was disabled.
- A full roster scan preceded point reads, allowing warm OS pages. The two engines consumed identical traces with seeds 42–45 and alternated which ran first. Each trial had 100,000 lookups per pattern. Misses append an `x` to real keys. Other absent-key distributions may behave differently.
- The benchmark checked every answer. Point throughput includes loop and validation overhead. Per-call latency times the lookup itself. Each check-in trial timed 1,000 new arrivals and tested the retries separately.
- The CSV preserves the printed precision of 68 phase observations from the two Windows console logs. The program computes medians before rounding. Recalculating from the CSV can change the last decimal digit. Roster operations count complete session scans.
- Results cover warm embedded calls on one machine. Larger datasets, cold reads, concurrent clients, sustained writes and network requests can change the comparison. CPU, storage model and resident memory were unrecorded. These runs measured LevelDB 1.23 only.
