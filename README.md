# kv-store

A small embedded C++17 key-value database for native Windows and Linux. It uses a small LSM-tree design with one mutable ordered map and multiple immutable sorted runs. No external database library is required.

## Windows 11 and VS Code

Clone the repository or extract the ZIP to a fresh directory on D: and open the folder containing build.cmd in VS Code. Use a local NTFS directory and a simple ASCII path. Install the Microsoft C/C++ extension. The script detects MSVC Build Tools or a recent thread-enabled MinGW-w64 g++ on PATH. If neither is present, install the Desktop development with C++ workload including the Windows SDK in Visual Studio Build Tools.

Press Ctrl+Shift+B or run these commands in PowerShell.

```powershell
.\build.cmd
.\build\kv.exe data put user:1 Umesh
.\build\kv.exe data compact
.\build\kv.exe data get user:1
.\build\kv.exe data scan user:
```

Look for All checks passed and then Umesh. Edit src/main.cpp for commands, src/kv_store.cpp for storage behavior and tests/test.cpp for regression tests. Rebuild after saving. Running a single source file omits the rest of the engine.

Windows uses exclusive lock-file access, binary file descriptors, _commit and MoveFileEx with replacement and write-through. The directory sync below applies to Linux. Windows has no equivalent directory sync in this implementation. Test on a disposable directory first.

## Linux demo

Use a Linux filesystem such as your WSL home directory. Install g++ and make, then run from the repository root.

```bash
make
make test
./build/kv data put user:1 Umesh
./build/kv data put user:2 Rahul
./build/kv data compact
./build/kv data del user:2
./build/kv data scan user:
./build/kv data get user:1
```

The scan prints only user:1 and Umesh. Each command reopens the database. A missing get exits with 1 and errors exit with 2. Use the C++ API in include/kv_store.h for binary strings. Each key and value can occupy up to 16 MiB.

## Trace a write through the engine

1. **Write-ahead log** — update appends a record and calls fsync before changing the MemTable. A completed write can be replayed after an abrupt exit. An interrupted operation can also appear after recovery.
2. **MemTable** — std::map owns the keys so temporary input buffers can disappear. A deletion stores a tombstone. Without it, a lookup could return an older value from disk.
3. **Disk lookup** — get checks the map first. On a miss it searches runs from newest to oldest using each run’s key-to-offset index and a positioned read. A tombstone stops the lookup. scan merges matching prefixes, giving newer entries priority.
4. **Flush** — at 1 MiB of WAL bytes by default, or on demand with the flush command, write just the MemTable as a new sorted run (SSTable). Keep tombstones because older runs may still contain the deleted value. The manifest lists active runs from oldest to newest.
5. **Compaction** — at eight existing runs, the next flush triggers a full merge. The compact command can also trigger a merge. It writes all live keys into one new run. Tombstones can be dropped because the merge covers every older version.
6. **Recovery** — opening loads the manifest, rebuilds each run index and replays the WAL in order. If a crash leaves the old WAL after manifest publication, replaying its absolute puts and deletes is idempotent.

The WAL and SSTables use little-endian 32-bit key length, value length (all ones means deletion), FNV-1a header checksum, key and value bytes, then a 32-bit FNV-1a payload checksum. Recovery truncates incomplete trailing log records and rejects checksum mismatches. Checksums cannot detect the removal of whole records or the loss of the manifest itself. Missing manifest-listed runs and a corrupt manifest are rejected. Keep backups.

## Try multiple SSTables on Windows

```powershell
$db = "build\demo-runs"
.\build\kv.exe $db put key old
.\build\kv.exe $db flush
.\build\kv.exe $db put key new
.\build\kv.exe $db flush
.\build\kv.exe $db get key
Get-ChildItem $db
.\build\kv.exe $db del key
.\build\kv.exe $db flush
.\build\kv.exe $db scan
.\build\kv.exe $db compact
Get-ChildItem $db
```

Start with a fresh directory. Two flushes create two runs (sst-1.sst and sst-2.sst); the lookup returns new. Deleting and flushing produces a tombstone in a newer run. Full compaction replaces the runs with one empty run because the deleted key has no live value.

## Publication and recovery ordering

The binary MANIFEST format is KV01, a little-endian uint32 count, that many uint32 run IDs in increasing order, then a uint32 FNV-1a checksum over the preceding bytes. ID zero identifies the legacy sorted.sst file. Old stores without a manifest can be opened and upgraded on the first successful flush or compaction.

1. Write the new run to a temporary file, sync it, close it and rename it into place. Sync the directory on Linux.
2. Write and sync a new manifest to a temporary file. Close it and replace the previous manifest. Sync the directory on Linux.
3. Reset and sync the WAL only after the manifest has been published.
4. For full compaction, close the old run handles and attempt to remove their files.

The manifest is authoritative. An unlisted run can be left behind if a process exits mid-publication or cleanup fails. Readers ignore it. A later publication may reuse an unlisted generation. Windows uses write-through file replacement, but lacks directory fsync in this implementation. The process-crash tests do not prove power-loss safety.

## Tests and limits

Run make test or build.cmd to exercise abrupt process exit, a partial log write, stale log replay, corruption, exclusive open, binary keys, four concurrent writers and 1,000 seeded operations compared against an ordered map. Regression tests also cover multiple run publication, tombstones, orphaned runs, automatic compaction, legacy store migration and corrupt manifests. These simulate selected failure cases and do not establish power-loss safety.

One process owns a database directory. Threads share one KVStore instance and operations serialize under a mutex. Use a dedicated trusted directory. A failed write may have reached disk. Reopen after an I/O error.

All run indexes stay in memory. Compaction materializes the live data in RAM and rewrites it while blocking reads and writes. Startup reads each run to build its index. This implementation is intended for small datasets and uses a run-count threshold with full merges. A useful next experiment is streaming, size-based compaction, measuring bytes written per user byte before and after the change.
