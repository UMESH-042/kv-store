# Synchronous write batches and group commit

To record two related changes together, submit them in one C++ call.

~~~cpp
#include "kv_store.h"

int main() {
    KVStore db("data/orders");
    WriteBatch changes;
    changes.put("order:42", "paid")
           .put("customer:7:order:42", "paid")
           .erase("pending:42");
    db.write(changes);
}
~~~

One scan sees either the old state or the new state. Separate reads can
straddle a write. A batch cannot check a balance, reserve a key or make an
earlier read conditional. Coordinate those operations in the application.
The CLI and HTTP API still expose single writes.

- A batch owns its strings. Do not modify it during a write. It can be reused
  with `clear()`. An empty batch does nothing. The last operation on a key wins.
- Submit up to 65,536 operations and 64 MiB of encoded records per batch.
  Include 16 bytes per operation plus the bytes in its key and optional value.
  The per-field limit remains 16 MiB. Size checks happen before enqueueing.
- The writer holds the original strings and an encoded copy during submission.
  Queued requests also consume memory. Limit concurrent large requests.
- An exception after appending can mean an unknown outcome. Close the store,
  reopen it and inspect the records before retrying. An acknowledgement
  follows a successful WAL sync and any triggered maintenance.

## How writers share a sync

Every single write or batch joins a per-store FIFO after encoding. The front
writer takes a prefix of at most 64 requests and 1 MiB of log bytes. A larger
request runs alone. A lone writer starts immediately. Other callers can queue
while a group performs I/O. No background thread or sleep is required.

The leader releases the queue lock and takes the mutation mutex. It appends
the group and syncs once. Reads can still see the prior state during that I/O.
The leader takes all reader locks to publish the complete group, then checks
the flush threshold. Flush and compaction take the same mutation mutex before
locking readers, so neither can reset the WAL during a commit. The leader
releases these locks before marking requests complete under the queue lock.

Each request has its own log record. If a crash interrupts the group, a prefix
of complete requests can appear on recovery. A multi-operation batch is one
such request and never recovers just a prefix of its operations. A failed
commit propagates an exception to the whole group and blocks further reads and
writes on that instance. The tests cover process exits and simulated torn tails.
They do not establish behavior after a power loss.

`db.write_stats()` reports counts for this instance. `operations` counts
individual changes. `write_requests` counts nonempty calls. `wal_syncs`
counts successful group syncs, excluding log resets, recovery and file
publication. `max_group_requests` records the largest group by call count.

## Compatibility

Back up a closed database before upgrading. The engine accepts old logs.
Single operations retain their original encoding. A multi-operation batch uses
a new WAL frame. An older executable rejects a log containing this frame.
To return to an older executable, first use the new engine to open the database,
successfully run `flush()`, close it and confirm `wal.log` is empty.
The SSTable and manifest formats have not changed. Never delete the log manually.

## Reproduce the comparison

From the patched repository, with Python 3.9+, Git and a C++17 g++ on PATH,
use the pre-change commit in your local repository.

~~~powershell
python tools/compare_writes.py --base 355f12d --rows 2048 --trials 3
~~~

The script reads the old source with Git, builds both engines sequentially
using the same driver and compiler flags, and stores a CSV under
`build/write-comparison-*/`. Every run writes a fresh database, closes it and
verifies every value after reopening. It removes only temporary benchmark
databases. The per-thread operation counts are equal. The order of the six
modes reverses on alternating trials.

The timer includes batch construction, WAL work, MemTable updates and joining
workers. Key and 128-byte value generation, database open and verification are
outside the timer. The 64 MiB flush threshold isolates WAL work. This test
does not measure sustained compaction, mixed reads or HTTP throughput.
Latency is per request, including all 32 rows for a batch. With only 64 batch
requests, p99 is the slowest request. Use more rows for tail latency analysis.

### Initial Linux results

[All 18 trials](write-batches-linux.csv) used GCC 14.2 on a shared Linux
workspace. The CSV identifies the local baseline snapshot prepared from the
pre-change engine and the merged developer guide. Its local commit ID differs
from the GitHub commit. The baseline sync count follows from one sync per put.
The patched engine reports its measured counter. Each cell is the median
of three trial measurements for 2,048 rows.

| Engine | Writers | Rows per call | WAL syncs | Rows/s | p50 ms | p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| Before | 1 | 1 | 2,048 | 1,101 | 0.558 | 3.179 |
| After | 1 | 1 | 2,048 | 1,699 | 0.524 | 2.140 |
| Before | 4 | 1 | 2,048 | 1,095 | 0.836 | 59.928 |
| After | 4 | 1 | 824 | 2,562 | 1.602 | 3.783 |
| After | 1 | 32 | 64 | 29,580 | 1.023 | 2.180 |
| After | 4 | 32 | 31 | 54,013 | 2.208 | 3.313 |

Four individual writers used about 60% fewer syncs, with higher median
request latency and lower p99. One writer issuing individual puts cannot
share a sync. Its rate varied substantially between trials, so the
single-writer difference is not evidence of a group commit benefit.
The 32-row modes require an application able to collect changes together.
Recheck on the target disk before using these results for capacity planning.

### Windows results

[Raw measurements](write-batches-windows.csv) from Windows 11, MSYS2 GCC 16.2.0,
baseline `355f12d`. Each row summarizes three trials of 2,048 unique inserts.
Every value was verified after reopening. The native MSVC 2019 x64 run
separately passed the engine, benchmark and attendance checks.

| Engine | Writers | Rows per call | WAL syncs | Rows/s | Request p50 (us) | Request p99 (us) |
|---|---:|---:|---:|---:|---:|---:|
| Before | 1 | 1 | 2,048 | 867.1 | 1,119.8 | 2,003.1 |
| After | 1 | 1 | 2,048 | 868.8 | 1,111.9 | 1,807.2 |
| Before | 4 | 1 | 2,048 | 842.8 | 1,128.4 | 63,990.7 |
| After | 4 | 1 | 830 | 2,111.3 | 2,081.4 | 3,147.5 |
| After | 1 | 32 | 64 | 23,754.5 | 1,329.8 | 1,978.8 |
| After | 4 | 32 | 32 | 48,124.4 | 2,659.8 | 3,159.1 |

With four writers making individual puts, throughput rose 2.51x while WAL
syncs fell 59.5%. Median request latency increased 84.5% as writers waited
for the group, while p99 fell 95.1%. Single-writer throughput changed by
only 0.2%. The older engine's sync count is inferred from one sync per put.

The four-writer batch case reached 48,124.4 rows/s with 32 rows per request.
Only 64 requests were timed per trial, so p99 is the slowest request.
The timer excludes data generation, reopening and verification. The workload
fits below the flush threshold and does not measure sustained compaction.
