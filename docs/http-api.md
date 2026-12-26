# Local JSON API preview

A single server opens one KVStore and shares it across requests. The Node.js client
uses HTTP on the same computer. A request never starts a CLI process.
For an extracted developer kit, follow `START-HERE.txt` at the archive root.
The v1.1.0 CLI archives exclude the HTTP server. The build instructions below
apply to a source checkout. In the kit, the binaries are at the archive root.

### Postman desktop

Import the two JSON files in `examples/postman`. In Local Vault add an enabled
secret named `KV_TOKEN` with the current server token as its value. Use the
exact allowed origin `http://127.0.0.1:4080`, including HTTP and the port.
The requests reference `{{vault:KV_TOKEN}}`. Each new server token requires a
Vault update. Leave the first two Connection requests on No Auth.

Start with Connection, then send Inventory in numerical order. The first
inventory request generates a fresh ID. Stop if its key already exists.
The last request checks that the deleted key returns 404. No preloaded
customer is required.

## Windows quick start

Use VS Code PowerShell from the repository root with CMake, Ninja and MSYS2 UCRT64
GCC on PATH. The first configuration downloads SHA-256 pinned cpp-httplib 0.72.0
and nlohmann/json 3.12.0 headers (both MIT) over HTTPS into the build directory.
Default engine builds do not download these. Include the respective dependency
licences if distributing a server binary.

~~~powershell
cmake -S . -B build/http -G Ninja -DCMAKE_CXX_COMPILER=g++ -DKVSTORE_HTTP=ON -DBUILD_TESTING=OFF -DKVSTORE_LOW_MEMORY=ON
cmake --build build/http --target kv-server --parallel 1
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\tools\start-http-demo.ps1
~~~

The optional KVSTORE_LOW_MEMORY setting uses more frequent GCC compiler garbage collection and disables optimization and debug symbols for the HTTP target. Use it with one build job on memory-constrained machines. Turn it off for optimized HTTP builds.

The demo starts a child server on 127.0.0.1:4080 with a temporary token.
It creates a unique customer, reads it, deletes it, checks the 404, runs the
optional Node 20+ example if installed, and stops its child. Data files stay
under data/http-demo/http-json-v1. No administrator privileges required.

## Keep a server running for your backend

Run in one PowerShell session. Use a dedicated data root. Never commit tokens.

~~~powershell
$bytes = New-Object byte[] 32
$rng = [Security.Cryptography.RandomNumberGenerator]::Create()
$rng.GetBytes($bytes)
$rng.Dispose()
$env:KV_TOKEN = [BitConverter]::ToString($bytes).Replace('-', '').ToLowerInvariant()
$env:KV_PORT = '4080'
$server = Start-Process .\build\http\kv-server.exe -ArgumentList 'data/shop-api','4080' -PassThru -NoNewWindow
~~~

Wait for the local URL. Start the backend in this same terminal to inherit the
environment. First run the example with **node examples/shop.mjs**.
Stop the process after clients have finished with **Stop-Process -Id $server.Id**
if the original process is still running. Remove the token with **Remove-Item Env:KV_TOKEN**.
On Linux, launch **./build/http/kv-server data/shop-api 4080** with KV_TOKEN set
to 64 random hexadecimal characters. Port 0 selects an available loopback port.

## Using the Node client in an Express backend

The following handler assumes the client module was copied beside your backend,
an existing Express app, and prior application authentication and authorization.
Keep the database token on the backend. Never send it to browser code.

~~~js
import { request } from './shop.mjs';
app.get('/customers/:id', async (req, res, next) => {
  if (!/^[0-9]{1,16}$/.test(req.params.id)) return res.sendStatus(400);
  try {
    const row = await request('GET', '/v1/kv/customer:' + req.params.id);
    return res.json(row.value);
  } catch (err) {
    if (err.status === 404) return res.sendStatus(404);
    return next(err);
  }
});
~~~

Create a record with **await request('PUT', '/v1/kv/customer:1001', {value:{name:'Umesh'}})**.
A missing key produces HTTP 404. The JSON value null is a valid stored value.

## HTTP contract

Use Authorization: Bearer <KV_TOKEN> on all database operations. Only the health
check is public. The token also grants maintenance rights. Use only with trusted
local clients. No TLS, user roles, replication or network exposure is provided.
Do not forward this port, publish it through a tunnel or connect production data.

| Method and path | Result |
| --- | --- |
| GET /health | 200 liveness only |
| PUT /v1/kv/customer:1001 | Send application/json with {"value":{"name":"Umesh"}}. Returns 204 |
| GET /v1/kv/customer:1001 | 200 with key and value or 404 |
| DELETE /v1/kv/customer:1001 | 204 including missing keys |
| GET /v1/scan?prefix=customer: | 200 with sorted items or 422 above 100 matches |
| GET /v1/stats | 200 with table and read counters |
| POST /v1/admin/flush | 204 after pending writes reach a sorted table |
| POST /v1/admin/compact | 204 after compaction |

Keys and prefixes use 1–128 ASCII letters, digits, underscores, colons, hyphens
and dots, with no leading dot. Requests have a 64 KiB body limit. Invalid JSON
or excessive nesting returns 400. Wrong MIME returns 415. Missing or incorrect
tokens return 401. Invalid routes return 404. Storage exceptions return 500.

Values are JSON stored inside DATA_ROOT/http-json-v1. Do not write raw CLI
strings into that directory. Existing Shelf and CLI databases are separate.
Four workers share one engine. Reads can overlap. Readers see the prior state while the WAL syncs. Write publication and compaction require exclusive access. A sequence of requests is not atomic.
Scans materialize all matching records before checking the result count.
Keep prefixes narrow. Compaction can block other requests. Measure HTTP
performance separately from the in-process engine benchmarks.

## Integration tests

Configure with BUILD_TESTING=ON and Python 3.8+ installed. Build the server,
then run **ctest --test-dir build/http -R http-api --output-on-failure**.
The test launches temporary servers, kills and reopens them, checks recovery,
validates requests and uses concurrent clients against independent keys.

## Benchmark the local HTTP API

Use Python 3.9+ with the standard library. From the repository root on Windows,
run the following against the built executable.

```powershell
python .\tools\http_benchmark.py .\build\http\kv-server.exe
```

On Linux use `python3 tools/http_benchmark.py build/http/kv-server`.
The tool starts a separate server with a temporary database, a random token
and a loopback port assigned by the OS. It writes a timestamped CSV beside the
executable. The existing demo server can stay running.

### Windows development build

Windows 11, MSYS2 UCRT64 GCC 16.2, Ninja, Python 3.14.11.
The build used `KVSTORE_LOW_MEMORY=ON`, which explicitly sets `-O0` for
the GCC server target. No Release build type was selected. Use these results
as a local development baseline. [All 18 trials](http-windows.csv) are available.

| Method | Clients | Requests/s | p50 ms | p95 ms | p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| GET | 1 | 879.91 | 0.810 | 1.310 | 14.654 |
| GET | 2 | 1,935.24 | 0.809 | 1.493 | 2.566 |
| GET | 4 | 2,400.32 | 1.451 | 2.948 | 4.038 |
| PUT | 1 | 443.68 | 1.913 | 2.624 | 16.183 |
| PUT | 2 | 751.25 | 2.217 | 2.914 | 11.094 |
| PUT | 4 | 872.54 | 4.378 | 5.715 | 7.239 |

Each cell is the median of three per-trial measurements. Each client sends
one request at a time over a reusable connection. Each trial starts with 12
untimed operations per client. GET trials read 2,000 small JSON values across
256 preloaded, flushed product keys. PUT trials insert 400 distinct small order
records. Verification reads after each write trial are outside the timed window.
The total request count per trial stays fixed as clients increase.

Timing includes Python client work, HTTP, authentication, JSON processing
and storage. The client validates GET responses within the measured time.
These are single-host measurements with separate read and write phases.
The embedded attendance benchmark uses different data and bypasses HTTP.

Four clients delivered the highest throughput tested. From two to four clients,
PUT throughput rose 16% while median PUT latency nearly doubled. Tail latency
varied across trials. Four-client PUT p99 ranged from 6.77 to 18.13 ms.
For longer samples, try `--reads 10000 --writes 2000 --trials 5`.
Compare builds on the same host using identical arguments and compiler settings.
