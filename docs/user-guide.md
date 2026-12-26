# KV-Store user guide

[Project home](../README.md) · [CLI commands](../README.md#command-reference) · [C++ API](#embed-the-engine) · [Backups](#back-up-and-restore) · [Troubleshooting](#troubleshooting)

A database is a **directory**. Give KV-Store a path and it creates any missing directories. Use the same path again to reopen your data. Relative paths start from your terminal's current folder. A typo can open a new empty database, even on a read.

Choose a trusted, writable local directory. The examples use fresh folders under `data/`, which Git ignores. Use a separate folder outside your checkout for data you want to keep.

## Install and build

### Windows with VS Code

1. Install either Visual Studio Build Tools with **Desktop development with C++** and a Windows SDK, or a recent 64-bit MinGW-w64 compiler with thread support. With MSYS2 UCRT64, make sure the compiler's `bin` folder is on PATH.
2. If you have Git and access to the repository, run the following in PowerShell from a parent folder. Otherwise extract the project ZIP and open the extracted directory that contains `build.cmd`.

```powershell
git clone https://github.com/UMESH-042/kv-store.git
Set-Location .\kv-store
```

3. In VS Code, select **File → Open Folder**, choose the project root, and select **Terminal → New Terminal**. Check that the terminal is PowerShell.
4. Run the entire build and test suite.

```powershell
Get-Location
.\build.cmd
if ($LASTEXITCODE -ne 0) { throw 'Build or tests failed' }
Get-ChildItem .\build\*.exe
```

Expect **All checks passed** and the four programs below. The script prefers MSVC when available, so a Visual Studio banner is normal even if `g++` works. The included VS Code task runs the same script with **Ctrl+Shift+B**. No WSL setup is required.

### Linux

Use a recent C++17 compiler with filesystem support and GNU Make. On Ubuntu or Debian, `sudo apt install build-essential git` installs the build tools. From a parent folder, run the following or extract the ZIP and enter the project root before running Make.

```bash
git clone https://github.com/UMESH-042/kv-store.git
cd kv-store
make all test
```

| Program under `build/` | Purpose |
|---|---|
| `kv` | Open a directory, execute one CLI command and exit |
| `tests` | Run the regression and process-crash tests |
| `bench` | Compare cache settings and measure write amplification |
| `attendance` | Generate and check synthetic attendance records |

Windows adds `.exe` to these names. The optional LevelDB package is used only by the separate comparison program.

## Watch a key change

This exercise creates two attendance records, corrects one and removes the other. The keys share a session prefix. Zero-padded IDs keep numeric and alphabetical order aligned. Keep using the same terminal so the database path variable stays available.

### Windows PowerShell

```powershell
$db = "data\lesson-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\build\kv.exe $db put att:01:007 present
.\build\kv.exe $db put att:01:042 late
.\build\kv.exe $db flush
.\build\kv.exe $db probe att:01:007 att:01:007 att:01:042
.\build\kv.exe $db put att:01:042 present
.\build\kv.exe $db del att:01:007
.\build\kv.exe $db flush
.\build\kv.exe $db stats
.\build\kv.exe $db scan att:01:
.\build\kv.exe $db get att:01:007
Write-Host "Missing key exit code = $LASTEXITCODE"
.\build\kv.exe $db compact
.\build\kv.exe $db stats
.\build\kv.exe $db scan att:01:
Get-ChildItem $db
```

### Linux Bash

```bash
db="data/lesson-$(date +%s)"
./build/kv "$db" put att:01:007 present
./build/kv "$db" put att:01:042 late
./build/kv "$db" flush
./build/kv "$db" probe att:01:007 att:01:007 att:01:042
./build/kv "$db" put att:01:042 present
./build/kv "$db" del att:01:007
./build/kv "$db" flush
./build/kv "$db" stats
./build/kv "$db" scan att:01:
./build/kv "$db" get att:01:007 || echo "Missing key exit code = $?"
./build/kv "$db" compact
./build/kv "$db" stats
./build/kv "$db" scan att:01:
ls -l "$db"
```

### What to look for

| Checkpoint | Expected result on a fresh database | Why |
|---|---|---|
| `probe` | Two `present` results, then `late`. A cache hit on the repeated key. | The three lookups share one store and block cache. |
| Second flush | `runs=2 records=4` | Two original records plus one update and one deletion marker. |
| First scan | Only `att:01:042` with value `present` | A scan resolves all versions and hides deleted keys. |
| Missing `get` | Exit code 1 | The newest entry for trainee 007 marks it deleted. |
| Full compaction | `runs=1 records=1` and the same live row | The merged table no longer needs the superseded values or deletion marker. |

Successful writes and maintenance commands normally print nothing. Exit code **0** means success, **1** means a missing `get`, and **2** means a command, file or database error. A `probe` prints `(missing)` for an absent key. An empty scan succeeds. Use the C++ API when binary bytes, tabs or newlines matter.

## Embed the engine

[examples/attendance.cpp](../examples/attendance.cpp) is a complete program. It uses a dedicated directory, closes the database, checks the recovered roster, compacts and checks again. Build from the repository root after the normal build has created `build/`. Pick **one** compiler below.

**Windows with MSYS2 UCRT64 g++** in VS Code PowerShell

```powershell
g++ -std=c++17 -O2 -pthread -Iinclude examples\attendance.cpp src\kv_store.cpp -o build\attendance-demo.exe
if ($LASTEXITCODE -ne 0) { throw 'Example build failed' }
.\build\attendance-demo.exe ("data\example-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
```

**Windows with MSVC** in an x64 Developer Command Prompt, from the project root

```bat
cl /nologo /std:c++17 /EHsc /O2 /Iinclude /Fobuild\ examples\attendance.cpp src\kv_store.cpp /Febuild\attendance-demo.exe
build\attendance-demo.exe data\example-%RANDOM%-%RANDOM%
```

**Linux with g++**

```bash
g++ -std=c++17 -O2 -pthread -Iinclude examples/attendance.cpp src/kv_store.cpp -o build/attendance-demo
./build/attendance-demo "data/example-$(date +%s)"
```

Expected output

```text
att:000001:000042	present
Verified after reopen and compaction.
```

For your own program, replace the example source file in the compile command with your file. Keep the project headers, `src/kv_store.cpp` and its local headers together. Include `"kv_store.h"` in your source.

### Options and return values

```cpp
// Example configuration inside your application
KVStore db("data/app", 4 * 1024 * 1024, 2 * 1024 * 1024);
db.put("profile:7", "");
auto result = db.get("profile:7");  // Has a value, which is an empty string.
db.erase("profile:7");
auto deleted = db.get("profile:7"); // std::nullopt
```

| API | Behavior |
|---|---|
| `KVStore(directory, flush_bytes, cache_bytes)` | Both optional sizes default to 1 MiB. The first controls when WAL size triggers a flush. The second limits cached block payload. Zero cache bytes disables caching. |
| `put(key, value)` and `erase(key)` | Synchronously append a replacement or deletion to the log. Both return `void`. |
| `write(batch)` | Apply [ordered puts and deletions](write-batches.md) as one atomic change. Flush before downgrading to an older executable. |
| `get(key)` | Returns `std::optional<std::string>`. Check for a value before dereferencing. |
| `scan(prefix)` | Returns an ordered `std::map<std::string, Value>` containing live results. An omitted prefix scans everything. Budget RAM for the whole result. |
| `flush()` and `compact()` | Publish pending changes or rewrite the entire store. These are synchronous operations. |
| `stats()` and `write_stats()` | Return [read and write statistics](../include/kv_store.h) for the open instance. |

Use one instance per database directory. Keep it alive while threads use it, then let it go out of scope to release the lock. Calls to `get()` and `scan()` can [run together](concurrent-reads.md). One scan sees a consistent view. Readers can see the last published state while a write syncs the WAL. Publishing that write and running compaction wait for active readers. Protect a sequence such as checking for an existing attendance entry and inserting it with application-level synchronization if multiple threads can perform it.

Keys and values can each hold up to 16 MiB. For embedded zero bytes, supply a length, for example `std::string("a\0b", 3)`. Choose an encoding for your application objects. A JSON value is opaque to the database. Prefix scans operate on the key.

## Read the files and counters

| File or counter | Meaning |
|---|---|
| `LOCK` | The operating system holds an exclusive lock while the store is open. An empty file can remain after close. |
| `wal.log` | Write-ahead log for pending changes. A zero-length log is normal after a flush. |
| `sst-N.sst` | Immutable sorted records for generation N. Old versions can coexist. |
| `MANIFEST` | Active table list. A fresh store can have only the log and lock until the first flush. |
| `runs`, `records` | Active table count and physical records in those tables. Pending writes are separate. |
| `wal_bytes`, `flushes`, `compactions` | Work done by this instance. Use the file listing to check the current WAL size. |
| `cache_hits`, `block_reads` | Point lookup activity. Logical block reads can come from an OS cache. |
| `mapped_bytes`, `lookup_index_bytes` | Virtual file ranges and additional lookup index capacity. Neither measures total resident memory. |

A new CLI invocation starts fresh counters. Use `probe` with multiple keys to observe cache reuse. A standalone `stats` can show zero write counters while the WAL contains records from an earlier process.

## Back up and restore

1. Stop all writers and close every store handle. Keep the database closed throughout the copy.
2. Copy the **whole directory** to a new path on separate storage. Include the WAL even if you see SSTables. Keep the original intact.
3. Make a working copy of that backup in a fresh directory. Check that the path and files exist before opening it, since the CLI creates missing directories.
4. Run `get` on known keys and `scan` on a small known prefix in the working copy. Compare the expected records before switching the application to the restored directory. Keep an untouched backup.

Example for the small Windows lesson above, using the same PowerShell session. This creates a local practice copy only.

```powershell
$copy = "$db-restore-test"
if (!(Test-Path "$db\wal.log") -or (Test-Path $copy)) { throw 'Check source and destination' }
Copy-Item -LiteralPath $db -Destination $copy -Recurse -ErrorAction Stop
Get-ChildItem $copy
.\build\kv.exe $copy scan att:01:
```

Never edit, truncate or remove live files. Mapped files must remain intact. Process-crash tests cover specific failure points. Power-loss recovery is unverified. See the [recovery matrix](architecture.md#process-crash-matrix).

## Run a small benchmark

Open [benchmark.html](benchmark.html) locally to explore the existing Windows results without running any workload. The chart embeds the [recorded CSV](windows-indexed-reads.csv) and works offline. Its **Export CSV** control downloads the full dataset.

For a quick test of your own build, choose the commands for your platform. These generate 128 initial records and 512 lookup requests per cache setting, with 64-byte values. They leave a disposable database under `build/`.

```powershell
$bench = "build\bench-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
.\build\bench.exe $bench 128 512 64
```

```bash
./build/bench "build/bench-$(date +%s)" 128 512 64
```

Look for **Benchmark verification passed**. This small check exercises the cache and compaction. The [Windows comparison](windows-indexed-reads.md) uses a different program and workload. Its [source](../tools/compare.cpp) requires LevelDB for the paired run. The engine and the example work independently of LevelDB.

## Troubleshooting

| Symptom | What to try |
|---|---|
| PowerShell cannot find `.\build.cmd` | Run `Get-Location` and `Get-ChildItem`. Open the extracted folder that contains both `build.cmd` and `src`. |
| Compiler unavailable | Install the Windows toolchain described above or check `where.exe g++` in a fresh PowerShell terminal. |
| The linker reports missing KVStore symbols | Compile `src/kv_store.cpp` with your program. Building only the open editor tab omits the engine. |
| Database locked or access denied | Close the other process, check directory permissions and confirm the path. Leave `LOCK` in place. |
| An expected key is missing | Check the absolute database path, exact key spelling and exit code. The newest version may be a deletion. |
| A write fails or the engine requests a reopen | Stop writes, close the instance, address the I/O problem and reopen. Check the value before retrying because the failed operation may have reached disk. |
| Bad checksum, invalid manifest or missing table | Preserve the directory, investigate storage errors and restore a known good backup to a separate path. Avoid deleting files to force a reopen. |
