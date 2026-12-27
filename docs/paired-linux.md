# How much does locality help?

On Linux, KV-Store at `962428e` was faster in all four paired trials when
90% of session requests selected from 128 keys. LevelDB won all four when
the requests selected random 8 KiB documents. Both profiles fit comfortably
in system memory. These are short synthetic tests of embedded C++ calls.

## What the numbers mean

The reference is **classic-level 3.0.0's LevelDB 1.20 variant** with SSE4.2
CRC support. The Windows 1.23 results in the README are a separate experiment.
Both engines ran on the same shared Linux VM (AMD EPYC 9V74, GCC 14.2,
C++17, -O2, NDEBUG). We alternated which engine ran first across four trials.
Each row shows separate medians, the ratio of those medians and the number
of pairs where KV-Store had greater throughput. Four pairs give limited
precision. A higher median with two wins is inconclusive.

Both engines used a 1 MiB block cache budget and a 16 MiB flush or write
buffer setting. LevelDB used 4 KiB blocks, 10 Bloom bits per key, checksum
verification, no compression and synchronous writes. KV-Store used its
native indexing, integrity checks and synchronous WAL. Equal cache budgets
leave differences in index memory, file layout and OS caching. Both engines
received the same operation inputs. Throughput includes timing overhead and
read validation. Latencies time individual API requests and the table takes
the median of per-trial p99s. No HTTP, network or client serialization.

## Single-caller applications

| Workload | KV ops/s | LevelDB ops/s | Ratio | KV wins | KV p99 µs | LevelDB p99 µs |
|---|---:|---:|---:|---:|---:|---:|
| sessions | 3,360,484 | 717,335 | 4.68x | 4/4 | 1.23 | 1.99 |
| catalog | 311,580 | 412,856 | 0.75x | 0/4 | 5.51 | 3.53 |
| documents | 79,723 | 211,556 | 0.38x | 0/4 | 89.51 | 15.26 |
| inventory | 3,455 | 2,840 | 1.22x | 2/4 | 2,619.95 | 3,172.61 |

## Point reads

| Workload | KV rows/s | LevelDB rows/s | Ratio | KV wins | KV p99 µs | LevelDB p99 µs |
|---|---:|---:|---:|---:|---:|---:|
| random, 100,000 keys, 1 reader(s) | 518,123 | 363,406 | 1.43x | 4/4 | 3.56 | 10.78 |
| random, 100,000 keys, 2 reader(s) | 1,216,471 | 689,727 | 1.76x | 4/4 | 2.37 | 3.76 |
| random, 100,000 keys, 4 reader(s) | 864,886 | 849,368 | 1.02x | 2/4 | 25.17 | 18.42 |
| random, 100,000 keys, 8 reader(s) | 673,980 | 893,283 | 0.75x | 0/4 | 192.36 | 24.06 |
| hot, 100,000 keys, 1 reader(s) | 4,947,049 | 613,904 | 8.06x | 4/4 | 0.17 | 2.81 |
| miss, 100,000 keys, 1 reader(s) | 7,826,627 | 1,204,093 | 6.50x | 4/4 | 0.27 | 2.35 |
| random, 1,000,000 keys, 1 reader(s) | 263,556 | 233,476 | 1.13x | 3/4 | 20.94 | 29.81 |
| random, 1,000,000 keys, 2 reader(s) | 638,669 | 560,155 | 1.14x | 2/4 | 6.07 | 4.27 |
| random, 1,000,000 keys, 4 reader(s) | 819,334 | 741,953 | 1.10x | 2/4 | 23.01 | 15.86 |
| random, 1,000,000 keys, 8 reader(s) | 695,210 | 662,108 | 1.05x | 2/4 | 192.98 | 54.70 |
| hot, 1,000,000 keys, 1 reader(s) | 4,430,921 | 582,818 | 7.60x | 4/4 | 0.22 | 2.93 |
| miss, 1,000,000 keys, 1 reader(s) | 4,081,148 | 580,594 | 7.03x | 4/4 | 0.61 | 7.87 |

## Synchronous inserts

| Workload | KV rows/s | LevelDB rows/s | Ratio | KV wins | KV p99 µs | LevelDB p99 µs |
|---|---:|---:|---:|---:|---:|---:|
| 1 writer(s), batch 1 | 1,043 | 912 | 1.14x | 3/4 | 4,386.04 | 4,998.94 |
| 2 writer(s), batch 1 | 1,102 | 1,383 | 0.80x | 1/4 | 8,643.14 | 5,936.44 |
| 4 writer(s), batch 1 | 1,945 | 2,070 | 0.94x | 2/4 | 6,559.55 | 6,641.66 |
| 8 writer(s), batch 1 | 2,745 | 3,056 | 0.90x | 2/4 | 7,641.48 | 7,715.53 |
| 1 writer(s), batch 16 | 9,761 | 10,462 | 0.93x | 1/4 | 5,917.96 | 6,230.18 |
| 1 writer(s), batch 32 | 20,869 | 21,457 | 0.97x | 1/4 | 4,933.22 | 5,745.86 |
| 1 writer(s), batch 128 | 77,703 | 85,855 | 0.91x | 1/4 | 4,948.40 | 3,642.43 |

## How to read the trade-offs

- For one reader and a million keys, KV-Store opened in 355.78 ms versus
  6.24 ms. KV-Store validates records and rebuilds its index on open. Peak
  RSS was 177.13 vs 161.60 MiB including inputs, expected answers and mapped
  pages. Directory files totaled 144.96 vs 138.06 MiB. These sizes do not
  measure write amplification.
- With eight readers at a million keys, KV-Store won two pairs. Its p99
  reached 193 µs versus 55 µs. At 100,000 keys it lost all four eight-reader
  pairs. Single-reader results cannot predict scaling.
- Batch throughput counts rows. Latency covers an entire batch, including
  construction from prepared inputs. Each batch requires one synchronous
  API call. The batch-128 case has just 64 requests per trial, so its p99
  is effectively the maximum. These short inserts do not measure sustained
  compaction pressure.

## Workloads and validation

[Applications](paired-apps.csv) use the [existing driver](../tools/workloads.cpp).
Both stores are seeded, compacted, reopened and kept open across four traces
per profile. Sessions use 8,192 keys and 128 B values with 90% of draws from
the first 128. Catalog uses 4,096 keys, 1 KiB and 10% misses. Each has
20,000 requests per trial. Documents use 512 keys and 10,000 reads.
Inventory uses 2,048 keys and 1,000 operations with 70% reads, 20% puts
and 10% deletes. The driver checks reads and the final state after reopening.

[Scale trials](paired-scale.csv) run each engine in a separate process.
We insert ordered even keys in batches of 4,096, compact and verify every
key after reopening. Each measured process reopens the store, warms up with
the first 10,000 requests, then runs all 100,000 requests across the stated
workers. The OS page cache stays enabled. Keys are eight hexadecimal digits.
128 B values encode the ID and use repeated padding. Random hits sample the
whole dataset, hot hits select the first 128 keys, and misses use odd keys.
Workers take every nth request from a seeded trace. Scheduling can vary.
Each write test starts empty and verifies all rows in another process.
Single puts insert 512 rows and batches insert 8,192. The CSV records
database size before close and Linux process peak RSS through measurement.

## Reproduce on Linux x86-64 with SSE4.2

Start in a fresh checkout with GCC, make, Python 3 and the unpacked
classic-level 3.0.0 source. Set L to its absolute LevelDB directory.
Run in Bash with a fresh build directory and an idle machine.

```bash
set -e
L=/absolute/path/to/classic-level/deps/leveldb/leveldb-1.20
bash tools/build-classic-level.sh "$L" sse42
flags=(-std=c++17 -O2 -DNDEBUG -pthread -Iinclude -isystem "$L/include" -DKV_CLASSIC_LEVEL)
g++ "${flags[@]}" -DKV_WITH_LEVELDB tools/workloads.cpp src/kv_store.cpp build/level-*/libleveldb.a -o build/apps
g++ "${flags[@]}" tools/paired_scale.cpp src/kv_store.cpp build/level-*/libleveldb.a -o build/scale
build/apps build/appdata > build/apps.csv
python3 tools/run_paired.py build/scale build/results
python3 tools/summarize_paired.py build/results/scale.csv build/apps.csv
```

The summary prints KV-Store first in each pair. After the workload dimensions
come throughput, ratio, KV wins, p99 in µs and, for scale tests, open time
in ms, peak RSS in MiB and directory size in MiB. To check the published
tables directly, run `python3 tools/summarize_paired.py docs/paired-scale.csv docs/paired-apps.csv`.
