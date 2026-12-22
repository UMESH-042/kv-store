# KV-Store developer kit

Open a terminal in the extracted folder that contains `START-HERE.txt`.
The CLI runs directly from this folder. Each command opens the database,
performs one operation and closes it. A database is a directory. Check the
path before reading, since a typo can create an empty database.

## Update a record, remove another and compact

Use a fresh practice directory. Both examples produce the same results.

### Windows PowerShell

```powershell
$db = "data/lesson-" + [guid]::NewGuid().ToString("N")
.\kv.exe $db put att:01:007 present
.\kv.exe $db put att:01:042 late
.\kv.exe $db flush
.\kv.exe $db put att:01:042 present
.\kv.exe $db del att:01:007
.\kv.exe $db flush
.\kv.exe $db stats
.\kv.exe $db scan att:01:
.\kv.exe $db compact
.\kv.exe $db stats
.\kv.exe $db scan att:01:
```

### Linux Bash

```bash
db=$(mktemp -d ./lesson-XXXXXXXX)
./kv "$db" put att:01:007 present
./kv "$db" put att:01:042 late
./kv "$db" flush
./kv "$db" put att:01:042 present
./kv "$db" del att:01:007
./kv "$db" flush
./kv "$db" stats
./kv "$db" scan att:01:
./kv "$db" compact
./kv "$db" stats
./kv "$db" scan att:01:
```

The first `stats` prints `runs=2 records=4`. The two original entries, an
update and a deletion marker occupy two sorted tables. Compaction reduces
this to `runs=1 records=1`. Both scans print just **att:01:042** followed by
a tab and **present**. The deleted record stays hidden after compaction.

## Command reference

On Windows use `.\kv.exe DIRECTORY COMMAND`. On Linux use `./kv DIRECTORY COMMAND`.
Quote paths and values that contain spaces.

| Command | Result |
|---|---|
| `put KEY VALUE` | Insert or replace a value. |
| `get KEY` | Print the current value. A missing key exits with code 1. |
| `del KEY` | Record a deletion. |
| `scan [PREFIX]` | List live rows in key order. An omitted prefix scans the entire store in memory. |
| `probe KEY ...` | Read several keys together to observe cache hits. |
| `flush` | Write pending records to a sorted table. |
| `compact` | Merge tables and pending changes, retaining live rows. |
| `stats` | Display file and index information. Operation counters reset on each invocation. |

Successful writes normally print nothing. Exit code 0 means success. Code 2
indicates a command, file or database error. A new process can recover pending
writes from the write-ahead log even before a flush.

## Keep your data safe

- Store important data outside the extracted kit. Only one process can own a database directory at a time.
- Keep the CLI database separate from the server's `data/api/http-json-v1` directory.
- Before upgrading, close all database processes and back up the entire directory, including `wal.log`, to separate storage. Test a copy by reading known keys before switching over.
- If a checksum fails or a table is missing, preserve the directory. Restore a known good backup to a new path. Keep the original files intact.

## Local HTTP and benchmarks

Start the server using `START-HERE.txt` in the kit root. The [HTTP guide](http-api.md#http-contract)
lists the routes and limits. Its build and integration test sections require
the source checkout. Use the server only on a trusted local machine.

Open `benchmark.html` in the kit root to explore recorded results offline.
The [Windows HTTP measurements](http-windows.csv) contain all 18 trials.
