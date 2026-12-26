# How KV-Store remembers a sale

An item starts with seven units. A customer buys one. The shop needs to record
both the new stock of six and a paid receipt. If the process stops halfway
through, which version will the next reader see?

KV-Store is a C++17 embedded database. The application owns a directory and
calls the engine directly. The CLI and optional HTTP server are clients of
that same engine. The storage design follows a log-structured merge tree
(LSM tree). It collects updates in memory, writes sorted files, and merges
those files over time. That makes an update cheap to append but gives a
reader several possible places to look.

## Run the experiment

Open the repository root in Windows PowerShell with g++ on PATH. The example
uses a fresh directory, leaves it available for inspection and rejects an
existing path.

~~~powershell
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++17 -O2 -pthread -Iinclude src/kv_store.cpp examples/trace_store.cpp -o build/trace_store.exe
if ($LASTEXITCODE -ne 0) { throw "Example build failed" }
$dir = "build/shop-" + [guid]::NewGuid().ToString("N")
.\build\trace_store.exe $dir
if ($LASTEXITCODE -ne 0) { throw "Example failed" }
Get-ChildItem $dir
~~~

On Linux, run the following from the repository root.

~~~sh
mkdir -p build
g++ -std=c++17 -O2 -pthread -Iinclude src/kv_store.cpp examples/trace_store.cpp -o build/trace_store
./build/trace_store "$(mktemp -d build/shop-XXXXXX)/store"
~~~

Read [the example](../examples/trace_store.cpp) alongside the
[public API](../include/kv_store.h) and [implementation](../src/kv_store.cpp).
Predict each state before stepping over the next call.

| Step | What changes | What a reader should see |
|---|---|---|
| 1. Put and flush | The first sorted table holds the original stock. | Stock 7, no receipt |
| 2. Write one batch | Two updates share a single log record. | Stock 6, receipt paid |
| 3. Close and reopen | Replay restores the unflushed sale to memory. | Stock 6, receipt paid |
| 4. Flush, delete, flush | The newest of three tables contains a deletion marker. | Stock 6, receipt absent |
| 5. Compact and reopen | A complete merge leaves one table containing one live key. | Stock 6, receipt absent |

## 1. Why write the same data twice?

The write-ahead log (WAL) preserves update order. A sorted string table
(SSTable) stores records in key order, which helps users find data later.
These two jobs need different layouts. The ordered in-memory map, called
the MemTable, connects them.

~~~cpp
WriteBatch sale;
sale.put("shop:stock", "6").put("shop:sale:42", "paid");
db.write(sale);
~~~

Follow `submit()` and `commit_group()`. The leader of a queue can append
several requests and sync the log once. The batch defines which changes
must recover together. Group commit lets independent requests share a
sync. A crash can leave a complete prefix of requests from a group.

In this example the initial put and the sale make **three changes, two
requests and two counted WAL syncs**. File publication and log resets have
separate sync work. The writer supplies the new stock explicitly. Two
cashiers independently reading seven and writing six could lose a sale.
Coordinate that read-modify-write sequence in the application.

## 2. What can a reader see during a write?

Imagine a breakpoint in `commit_group()` just before `files::sync(log_fd)`.
The writer holds the mutation mutex. The old in-memory state is still valid,
so a concurrent `scan("shop:")` can return seven and no receipt. After the
sync, the writer takes all 16 reader slots, applies both changes and releases
the slots. A subsequent scan sees six and the paid receipt.

Each read holds one slot. Threads assigned the same slot can wait for each
other. Writers also wait for long scans. Flush and compaction can still
pause readers. **Two separate gets may straddle publication.** Use one
scan to inspect both keys together. See `test_reads_during_sync` and
`test_batch_visibility` in [the engine tests](../tests/test.cpp).

## 3. Why does a lookup find the right version?

Follow `get()` for `shop:stock`. The pending map wins over every disk
version. If the map has no entry, the engine visits the newest table first.

1. Skip tables outside the key range. A negative Bloom-filter result also rules out a table.
2. A positive result only means the key might exist. A sparse index locates a block. Short hash tags narrow down candidate records within it.
3. Pin the immutable block in memory while decoding it. Check the record and compare the full key, since different keys can have the same tag.
4. Return the newest matching value or stop immediately at a tombstone. Continuing past a tombstone could bring back an older value.

The point-read cache divides locking across shards but shares a payload
budget. An uneven distribution of hot keys can use spare capacity in other
shards. A resident block can reuse a previously successful record-body
checksum. The trade-off is that a later change to the same bytes in memory
can go undetected until that copy is discarded. Scans bypass the point-read
cache and merge records into a separate result map.

## 4. What survives a crash?

On open, the constructor locks the directory, reads the manifest to find
the active tables and replays the WAL. An incomplete final frame can be
trimmed. A damaged complete record can raise an error. A failed sync has an
uncertain outcome, so reopen and inspect the store before retrying.

| Process stops just after | Why reopening works |
|---|---|
| WAL sync | A complete batch can replay even if the caller never got its reply. |
| New table written | The old manifest still selects the previous tables. The log supplies missing updates. |
| Manifest replaced | The new table is live. Reapplying the same puts and deletes gives the same state. |
| WAL reset | The published tables already contain the changes. |

The tests truncate a sample batch at **149 byte positions** and inject
process exits at these four stages. They cover process recovery. Sudden
power loss and device failures need separate testing.

## 5. Why compact if lookups already work?

Immutable tables preserve old values, so updates consume space and reads
may check several tables. `stream_merge()` advances sorted cursors and
keeps the newest version of each key. A partial merge keeps deletion
markers when older tables remain. A full merge sees every version and can
discard both the receipt and its marker. The cost is extra disk writes
and time holding exclusive access.

## Explain the design in an interview

> I built a small embedded database to understand durability and concurrent
> reads. I separated the moment a write reaches the log from the moment
> readers see it. Readers can keep using the last published state during
> sync. The writer then publishes a complete batch together. I checked
> recovery by cutting a log record at 149 byte boundaries and restarting
> the process at four points in the write path.

Use the [benchmark report](pr5-benchmarks.md) to explain one result and one
limit. A faster cached lookup tells you little about how long a disk sync
will take. For more detail, see [write batches](write-batches.md),
[concurrent reads](concurrent-reads.md) and the [architecture](architecture.md).
