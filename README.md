# kv-store

A small embedded C++17 key-value database for native Windows and Linux. It uses a simplified LSM design with one mutable ordered map and one immutable sorted file. No external database library is required.

## Windows 11 and VS Code

Extract the ZIP to a fresh directory on D: and open the folder containing build.cmd in VS Code. Use a local NTFS directory and a simple ASCII path. Install the Microsoft C/C++ extension. The script detects MSVC Build Tools or a recent thread-enabled MinGW-w64 g++ on PATH. If neither is present, install the Desktop development with C++ workload including the Windows SDK in Visual Studio Build Tools.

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
3. **Disk lookup** — get checks the map first. On a miss it uses an ordered key-to-offset index and a positioned read. scan merges matching prefixes, giving pending entries priority.
4. **Compaction** — at 1 MiB of log bytes by default, or on demand, flush merges all live keys into a temporary file, syncs it, renames it and syncs the directory before resetting the log. All older versions are covered by this merge, so tombstones can be dropped.
5. **Recovery** — opening rebuilds the index and replays the log in order. A crash after rename can leave the old log. Applying the same sequence of absolute puts and deletes twice yields the same result.

Both files use little-endian 32-bit key length, value length (all ones means deletion), FNV-1a header checksum, key and value bytes, then a 32-bit FNV-1a payload checksum. Recovery truncates incomplete trailing log records and rejects checksum mismatches. Checksums cannot detect removal of whole records or a missing file. Keep backups.

## Tests and limits

Run make test to exercise abrupt process exit, a partial log write, stale log replay, corruption, exclusive open, binary keys, four concurrent writers and 1,000 seeded operations compared against an ordered map. These simulate selected failure cases and do not establish power-loss safety.

One process owns a database directory. Threads share one KVStore instance and operations serialize under a mutex. Use a dedicated trusted directory. A failed write may have reached disk. Reopen after an I/O error.

The full key index stays in memory. Compaction materializes the live data in RAM and rewrites the entire file while blocking reads and writes. This implementation is intended for small datasets. A useful next experiment is a streaming merge of multiple sorted runs, measuring bytes written per user byte before and after the change.
