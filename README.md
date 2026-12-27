# KV-Store

**[Open the benchmark explorer ↗](https://umesh-042.github.io/kv-store/)** · [Quick start](#quick-start) · [Architecture](docs/architecture.md) · [User guide](docs/user-guide.md)

KV-Store is a C++17 database that saves keys and values in a local directory on Windows or Linux. An attendance system inspired the project. How does a check-in survive a restart, and how can we find it quickly?

## Quick start

Pick one path. Each example saves an attendance record and reads back `present`. Use a fresh practice folder. Repeating a write replaces that key’s value.

| I want to… | Start here | What opens the database? |
|---|---|---|
| Try a few commands | [Command line](#command-line) | Each command opens a local folder |
| Save data inside my C++ app | [Embedded C++](#c-application) | Your app opens the folder directly |
| Connect a Node.js or Python backend | [Local HTTP](#local-http) | One server owns the folder and clients send requests |

### Command line

Download the [developer kit](https://github.com/UMESH-042/kv-store/releases) for your platform, extract it and open a terminal beside `START-HERE.txt`. No compiler is needed. The first write creates `data/cli-demo`.

**Windows PowerShell**

```powershell
.\kv.exe data/cli-demo put session:01:trainee:42 present
.\kv.exe data/cli-demo get session:01:trainee:42
.\kv.exe data/cli-demo scan session:01:
```

**Linux Bash**

```bash
./kv data/cli-demo put session:01:trainee:42 present
./kv data/cli-demo get session:01:trainee:42
./kv data/cli-demo scan session:01:
```

The lookup prints `present`. The scan lists everyone in session 01. Reopen the terminal in the same folder and repeat just the `get` command to check persistence. A different path can create a new empty database.

[Update, delete and compact records](docs/kit-guide.md) · [Build the latest CLI from source](docs/user-guide.md#install-and-build)

### C++ application

Download or clone the **source repository**. Save this as `demo.cpp` beside `Makefile`. The constructor creates or reopens the database. Keep the instance open while your app runs.

```cpp
#include "kv_store.h"
#include <iostream>

int main() {
    KVStore db("data/cpp-demo");
    db.put("session:01:trainee:42", "present");
    auto status = db.get("session:01:trainee:42");
    std::cout << status.value_or("missing") << '\n';
}
```

Compile from the repository root with C++17 and g++ (MinGW-w64 on Windows).

```bash
g++ -std=c++17 -O2 -pthread -Iinclude demo.cpp src/kv_store.cpp -o demo
```

Run `./demo` on Linux or `.\demo.exe` in Windows PowerShell. For a full example with recovery checks, see [attendance.cpp](examples/attendance.cpp) and [build instructions](docs/user-guide.md#embed-the-engine).

### Local HTTP

Use an extracted kit containing `kv-server` or `kv-server.exe`. Start in a fresh terminal at the kit root. The server owns `data/api/http-json-v1`. Keep this directory separate from the CLI and C++ examples. The token grants full access. Keep it on the backend and never expose the port publicly.

**1. Start the server** using one of these options.

<details>
<summary>Windows PowerShell</summary>

```powershell
$server = .\start-server.ps1
Invoke-RestMethod http://127.0.0.1:4080/health
```

</details>

<details>
<summary>Linux Bash</summary>

```bash
export KV_PORT=4080
export KV_TOKEN="$(od -An -N32 -tx1 /dev/urandom | tr -d ' \n')"
./kv-server data/api "$KV_PORT" &
server=$!
```

Wait for the listening address, then run `curl -fsS http://127.0.0.1:4080/health`.

</details>

**2. Check for status `ok`.** Run either client in the **same terminal** so it inherits the token. Save the example file at the kit root.

<details>
<summary>Node.js 20+ · Save as checkin.mjs and run node checkin.mjs</summary>

```js
import { request } from './examples/shop.mjs';

const path = '/v1/kv/session:01:trainee:42';
await request('PUT', path, { value: 'present' });
const record = await request('GET', path);
console.log(record.value);
```

</details>

<details>
<summary>Python 3 · Save as checkin.py and run python checkin.py (python3 on Linux)</summary>

```python
import json
import os
from urllib.request import Request, urlopen

url = "http://127.0.0.1:4080/v1/kv/session:01:trainee:42"
headers = {"Authorization": "Bearer " + os.environ["KV_TOKEN"],
           "Content-Type": "application/json"}
body = json.dumps({"value": "present"}).encode()
with urlopen(Request(url, data=body, headers=headers, method="PUT"), timeout=5) as response:
    assert response.status == 204
with urlopen(Request(url, headers=headers), timeout=5) as response:
    print(json.load(response)["value"])
```

</details>

**3. Stop the demo** after the client prints `present`.

- PowerShell — `Stop-Process -Id $server.Id` then `Remove-Item Env:KV_TOKEN`
- Bash — `kill "$server"` then `unset KV_TOKEN`

[Postman examples and API reference](docs/http-api.md) · [Kit setup and troubleshooting](docs/START-HERE.txt)

## Benchmarks

[Explore 23 Linux cases](https://umesh-042.github.io/kv-store/#linux) or [read the full report](docs/paired-linux.md). These are synthetic, single-caller medians from four trials per engine on a shared Linux VM. The comparison uses KV-Store `962428e` and the LevelDB 1.20 variant in classic-level 3.0.0.

| Synthetic workload | KV-Store ops/s | LevelDB ops/s | KV-Store wins |
|---|---:|---:|---:|
| Sessions, 8,192 keys, 128 B | 3,360,484 | 717,335 | 4/4 |
| Catalog, 1 KiB, 10% misses | 311,580 | 412,856 | 0/4 |
| Random documents, 8 KiB | 79,723 | 211,556 | 0/4 |
| Inventory, 30% mutations | 3,455 | 2,840 | 2/4 |
| Random hits, 1 million keys, 128 B | 263,556 | 233,476 | 3/4 |

The million-key random test also shows the cost of preparing the index.
Median open time was **356 ms vs 6 ms** and peak process memory was
**177 vs 162 MiB**, including the driver. Lookup throughput excludes opening.
The inventory trials split evenly, so there is no clear winner there.

**Earlier Windows experiments** cover [attendance with LevelDB 1.23](https://umesh-042.github.io/kv-store/#embedded) and [local HTTP requests](https://umesh-042.github.io/kv-store/#http). Their workloads and builds differ from the Linux study. Compare results within each experiment.

[Offline dashboard](https://github.com/UMESH-042/kv-store/raw/refs/heads/main/docs/benchmark.html) · [Application CSV](docs/paired-apps.csv) · [Read and write CSV](docs/paired-scale.csv)

## How it works

| Operation | What the engine does |
|---|---|
| Write | Synchronizes a write-ahead log (WAL), then updates an ordered in-memory map. |
| Flush | Writes the map to an immutable sorted file (SSTable), publishes the active file list, then resets the log. |
| Read | Checks memory first, then searches newest tables first. Bloom filters rule out many misses. Indexes and a block cache reduce repeated work. |
| Compact | Merges sorted records, keeps the newest version and drops deletion markers when safe. |
| Recover | Reopens the tables listed in the manifest and replays the log. |

[System design and trade-offs](docs/system-design.md) · [Architecture diagram and crash recovery](docs/architecture.md) · [Implementation](src/kv_store.cpp) · [Regression tests](tests/test.cpp)

[Follow a write through the code](docs/engine-walkthrough.md) · [Atomic batches](docs/write-batches.md) · [Concurrent reads](docs/concurrent-reads.md)

## Before using real data

- One process owns each store. Threads can [read and scan concurrently](docs/concurrent-reads.md) on one instance. Reads can continue during WAL append and sync. Publishing a write group, flushing and compaction take exclusive access.
- Keys and values are binary strings up to 16 MiB each. Scans collect matching records in memory.
- Batches apply writes atomically. A read followed by a write is two operations. There are no read-write transactions, replication or snapshots.
- Tests cover selected process crashes. Power-loss durability remains unverified. Keep [backups of the closed database](docs/user-guide.md#back-up-and-restore).

[Contributing](CONTRIBUTING.md) · [Maintainer guide](docs/maintainers.md) · [MIT licence](LICENSE)
