# Designing a local key-value database

[Implementation map and file layout](architecture.md) · [Recovery tests](../tests/test.cpp) · [Workload results](workloads.md)

## Start with the application

A desktop application needs to look up one object, list related objects in key order, and reopen the same data tomorrow. A single process can own a local folder. One C++ object holds the lock, in-memory data, table handles and cache. The CLI is a short-lived client of this same library.

| Use case | Key | Value | Efficient operation | Extra work |
|---|---|---|---|---|
| Saved links | `link:7f3a` | JSON bookmark | Read one ID or scan `link:` | Search inside notes needs application code |
| Attendance | `att:000042:000007` | `present` | Scan one session or read one trainee in it | A trainee's complete history spans sessions |
| Local sessions | `session:86bf` | Encoded state | Look up a session ID | The application must implement expiry |

A second index such as `trainee:000007:000042` could support another access pattern. Use one [write batch](write-batches.md) to change both keys together. Separate writes can leave the two inconsistent after a crash. Coordinate concurrent read-modify-write sequences at the application layer.

## Data flow

```mermaid
flowchart TD
    App[Application or CLI] --> API[Shared KVStore instance]
    API -->|Put or erase| Log[Append and sync log]
    Log --> Map[Ordered memory table]
    API -->|Get| Check{Entry in memory?}
    Check -->|Yes| Result[Value or missing]
    Check -->|No| Index[Newest tables first]
    Index -->|Range, filter and tags| Read[Cache or file block]
    Read -->|Check key and checksum| Result
    Map -->|Flush| Run[New sorted file]
    Run --> Manifest[Replace manifest]
    Manifest --> Reset[Reset log]
    Boot[Reopen] -->|Load listed files| Index
    Boot -->|Replay log| Map
```

### A failure worth reasoning through

Suppose table 1 contains `link:07 = unread`. The application updates it to `read` and flushes. The engine publishes table 2, then replaces the manifest, then resets the log. If the process stops between the first two actions, recovery ignores the unlisted table and replays the change. If it stops after the new manifest becomes active, replaying the same absolute value leaves the result unchanged.

A later deletion writes a marker. A read must stop on that marker. A partial merge must keep it while an older table could resurrect the link. A full merge can discard both records. See the [tested crash boundaries](architecture.md#process-crash-matrix).

## Choices and costs

| Design choice | Benefit | Cost and limit |
|---|---|---|
| Synchronous WAL per writer group | Recover acknowledged writes across tested process exits | Sync latency affects check-ins. A failed call can still have reached disk. |
| [Shared reads](concurrent-reads.md) plus a FIFO writer queue | Reads can overlap. A scan sees a consistent state. | Long scans delay writers. Compaction blocks readers. A get followed by a put can race. |
| Immutable runs with a manifest | Replace a set of files in a defined order | Merging needs temporary space for the output alongside the inputs. |
| Rebuild filters and indexes at open | Validate all sorted records and keep the format simple | Startup grows with stored bytes. Reuse an open handle. |
| Bloom filters and record tags | Reject many absent keys and reduce decodes | Extra RAM and false positives. Full key comparison remains necessary. |
| Prefix scan into an ordered map | Convenient complete result | Memory increases with matching records. There is no streaming scan API. |

## Correctness boundary

A write updates the log before memory. Readers can overlap each other and an in-flight WAL sync. A write group becomes visible to readers as a unit after sync. This API offers no general transaction, snapshot, rollback or cross-process coordination beyond the exclusive directory lock. Different calls can observe different states. Checksum errors and missing listed tables fail opening. Power-loss guarantees across operating systems, storage controllers and filesystems remain unverified.

This is a single local engine. A network partition between replicas is outside the design. Replication would require decisions about who accepts writes, how to handle conflicting updates and what a successful acknowledgement means. A future network server would also need authentication, bounded requests and backpressure.

## Where to measure next

For a proposed application, collect representative key and value lengths, read/write mix, popularity, miss rate and concurrency. Compare throughput, p99, startup and memory with the same durability settings. Use synthetic records with those characteristics. The [four application traces](workloads.md) show why evidence from one access pattern does not transfer automatically.
