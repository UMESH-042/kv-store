# What changed when readers could overlap?

**Session lookups improved on both systems. Mixed inventory results varied.**
The comparison is between the group-commit baseline `6d8dedf` and the revised
concurrent engine in PR #5. It includes changes to locking, caching and
record verification. This experiment cannot assign a speedup to one change.

## Single-threaded applications

Each cell gives pooled operations per second, rounded to the nearest operation.
Read a column from baseline to revision. Compare builds on the same machine.

| Workload | Windows, MSVC | Linux A, GCC | Linux B, GCC |
|---|---:|---:|---:|
| Sessions | 1,723,206 → 2,839,286 (+64.8%) | 2,304,764 → 4,070,539 (+76.6%) | 2,273,491 → 4,137,135 (+82.0%) |
| Catalog | 279,289 → 520,162 (+86.2%) | 539,949 → 546,508 (+1.2%) | 579,721 → 677,653 (+16.9%) |
| Documents | 90,330 → 119,214 (+32.0%) | 86,277 → 101,966 (+18.2%) | 89,491 → 116,185 (+29.8%) |
| Inventory | 2,608 → 3,543 (+35.9%) | 6,936 → 5,332 (−23.1%) | 5,622 → 7,740 (+37.7%) |

[Windows pooled rates](pr5-windows-summary.csv) · [Linux A trials](pr5-linux-a.csv) ·
[Linux B trials](pr5-linux-b.csv) · [Workload definitions](workloads.md#four-scenarios-beyond-attendance)

The Windows CSV contains the pooled rates from the MSVC review log. Each
Linux CSV contains 64 trial summaries. The four passes run baseline, revised,
revised, baseline. Each pass uses a fresh database per profile and four
trials per profile. Pool equal-sized trials by dividing total operations by
total elapsed time, equivalent to the harmonic mean of the rates. Each build
performs 160,000 timed session lookups. Of every ten, nine target a hot set
of 128 keys and one draws from all 8,192. Each value is 128 bytes.

The driver uses a 1 MiB block cache and a 16 MiB flush threshold. It checks
every read and reopens each store to verify its contents. These are synthetic
embedded calls. The timers include answer checking and do not include HTTP,
process startup, seeding or reopening. The single-threaded results measure
the whole read path, including reuse of verified immutable records.

## Why the inventory numbers disagree

Inventory has 700 reads, 200 puts and 100 deletes per trial. Each mutation
waits for its own WAL sync. With one caller, there is no other reader to
make progress while a write waits. The four Windows passes tell the story.

| Pass | Build | Operations/s | Write p99, µs | Writes taking at least 10 ms |
|---|---|---:|---:|---:|
| 1 | Baseline | 3,654.5 | 1,271.9 | 0 |
| 2 | Revised | 3,521.7 | 1,331.4 | 1 |
| 3 | Revised | 3,564.2 | 1,384.6 | 0 |
| 4 | Baseline | 2,026.8 | 34,501.4 | 35 |

The first baseline pass beat both revised passes. The last baseline pass
had 35 long writes. Across all 2,400 writes per build, median Windows write
latency **rose from 831.0 to 912.2 µs** while p99 fell from 30,109.7 to
1,338.8 µs. Read p99 fell from 9.0 to 7.7 µs. Linux write p99 went from
1,849.4 to 3,144.0 µs in A and from 1,771.0 to 986.3 µs in B.

These percentiles come from pooled individual calls, not averages of
per-trial percentiles. A new comparison
also leaves raw inventory events in each pass directory. The data support
no reliable inventory throughput gain. Keep the sync policy unchanged
when comparing results.

## Concurrent warm reads

The separate [warm-cache experiment](../tools/compare_reads.py) divides
262,144 successful reads across threads. The 2,048 keys have 128-byte
values. All 40 measured runs had zero misses. Each number below is the
median of five runs on a shared Linux host with GCC 14.2. The two p99
columns are medians of each run's 99th percentile.

| Readers | Baseline reads/s | Revised reads/s | Ratio | Baseline p99, µs | Revised p99, µs |
|---:|---:|---:|---:|---:|---:|
| 1 | 2,285,217 | 4,296,986 | 1.88× | 0.560 | 0.260 |
| 2 | 780,781 | 6,699,062 | 8.58× | 35.403 | 0.431 |
| 4 | 931,350 | 10,792,488 | 11.59× | 41.952 | 0.651 |
| 8 | 778,822 | 11,097,940 | 14.25× | 133.659 | 1.151 |

[All 40 measurements](pr5-warm-linux.csv). The 14.25× ratio compares
**two builds at eight threads**. Within the revised build, moving from
one to eight threads gave 2.58×, with little gain beyond four. The old
build serialized readers and slowed under contention. A cache miss,
a scan or a different scheduler can change the results substantially.

## What the concurrency test establishes

In a separate Windows experiment, a test hook delayed every 32nd write by
32 ms before a real sync. During the injected pauses, 16 of 16 revised reads
returned the previous value before the writer continued. The earlier
candidate allowed 0 of 16. This is a controlled check of visibility during
a stall. It does not estimate real disk speed. The automated
`test_reads_during_sync` in [the tests](../tests/test.cpp) exercises the
same ordering with a barrier and also covers sync failure.

## Reproduce the measurements

Use the PR source or the corresponding merged revision. From the repository
root with Python 3, Git and g++ on PATH, run

~~~sh
python tools/compare_profiles.py --base 6d8dedf
python tools/compare_reads.py --base 6d8dedf --reads 262144 --trials 5
~~~

For MSVC, run the following in an x64 Visual Studio developer shell.

~~~powershell
python tools/compare_profiles.py --base 6d8dedf --compiler cl
~~~

The same [application driver](../tools/workloads.cpp) builds against both
source trees. The Windows measurements used MSVC 19.29 x64, C++17,
`/O2 /DNDEBUG`. Linux used GCC 14.2, C++17, `-O2 -DNDEBUG -pthread`.
Results go to new folders under `build/`. Preserve the trial CSVs, compiler
version, machine context and any outliers when reporting another run.

Linux used a local reconstruction of the pre-concurrency source. Its
local commit ID is recorded in the warm-read CSV. Check the upstream
baseline with `git rev-parse 6d8dedf:include 6d8dedf:src`. The matching
trees are `c2d0be94ed32363194aeb75781d9a64423cfdfbf` and
`51114854ae1c49917eddbdf7ab78cb77568b212c`. The older fixed-shard
prototype remains in [the concurrency notes](concurrent-reads.md) for
historical comparison.
