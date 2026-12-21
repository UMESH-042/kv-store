"""Local HTTP benchmark. Python 3.9+, standard library only.
Run python tools/http_benchmark.py build/http/kv-server.exe
Each phase uses one persistent connection per client, reconnecting as needed.
"""
import argparse
import concurrent.futures
import csv
from contextlib import closing
import http.client
import json
import math
import os
from pathlib import Path
import queue
import secrets
import statistics
import subprocess
import tempfile
import threading
import time


def require(ok, detail):
    if not ok:
        raise RuntimeError(detail)


def benchmark(port, token, args, output):
    def connect():
        return http.client.HTTPConnection("127.0.0.1", port, timeout=15)

    headers = {"Authorization": "Bearer " + token, "Content-Type": "application/json"}

    def request(conn, method, path, value=None):
        body = json.dumps({"value": value}) if method == "PUT" else None
        conn.request(method, "/v1/" + path, body, headers)
        response = conn.getresponse()
        raw = response.read()
        require(response.status == (200 if method == "GET" else 204),
                f"{method} {path} returned {response.status}")
        if method == "GET":
            require(json.loads(raw) == {"key": path[3:], "value": value},
                    f"Wrong data for {path}")

    def product(i):
        return {"id": i, "name": "Laptop", "stock": 50}

    with closing(connect()) as conn:
        for i in range(256):
            request(conn, "PUT", f"kv/product:{i}", product(i))
        request(conn, "POST", "admin/flush")

    writer = csv.writer(output)
    writer.writerow("method clients trial requests wall_ms requests_s p50_ms p95_ms p99_ms".split())

    def phase(method, clients, trial):
        count = (args.reads if method == "GET" else args.writes) // clients
        prefix = f"kv/order:{clients}:{trial}:"
        clock = time.perf_counter_ns
        start = []
        gate = threading.Barrier(clients, action=lambda: start.append(clock()), timeout=30)

        def worker(user):
            with closing(connect()) as conn:
                def operation(i):
                    if method == "GET":
                        idx = (user * 53 + i * 97) % 256
                        request(conn, "GET", f"kv/product:{idx}", product(idx))
                    else:
                        request(conn, "PUT", f"{prefix}{user}:{i}", {"client": user, "order": i})
                try:
                    for i in range(-12, 0):
                        operation(i)
                    gate.wait()
                except Exception:
                    gate.abort()
                    raise
                times = []
                for i in range(count):
                    before = clock()
                    operation(i)
                    end = clock()
                    times.append(end - before)
                return times, end

        with concurrent.futures.ThreadPoolExecutor(max_workers=clients) as pool:
            results = list(pool.map(worker, range(clients)))
        elapsed = (max(end for _, end in results) - start[0]) / 1e9
        samples = sorted(t for times, _ in results for t in times)
        n = len(samples)
        percentiles = [samples[math.ceil(n * p / 100) - 1] / 1e6 for p in (50, 95, 99)]
        if method == "PUT":
            with closing(connect()) as conn:
                for user in range(clients):
                    for i in range(count):
                        request(conn, "GET", f"{prefix}{user}:{i}", {"client": user, "order": i})
        rate = n / elapsed
        writer.writerow([method, clients, trial, n, f"{elapsed*1000:.3f}", f"{rate:.2f}",
                         *[f"{p:.4f}" for p in percentiles]])
        output.flush()
        return [rate, *percentiles]

    print("Median across trials | latency in milliseconds")
    for method in ("GET", "PUT"):
        for clients in (1, 2, 4):
            rows = [phase(method, clients, trial) for trial in range(1, args.trials + 1)]
            rate, p50, p95, p99 = map(statistics.median, zip(*rows))
            print(f"{method} clients={clients} req/s={rate:.1f} p50={p50:.3f} "
                  f"p95={p95:.3f} p99={p99:.3f}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("--reads", type=int, default=2000)
    parser.add_argument("--writes", type=int, default=400)
    parser.add_argument("--trials", type=int, default=3)
    args = parser.parse_args()
    if args.trials < 1 or any(n < 4 or n % 4 for n in (args.reads, args.writes)):
        parser.error("Use positive trials and positive multiples of four for reads and writes")
    exe = args.server.resolve(strict=True)
    report = exe.parent / f"http-{time.strftime('%Y%m%d-%H%M%S')}-{os.getpid()}.csv"
    token = secrets.token_hex(32)
    with tempfile.TemporaryDirectory(prefix="kv-http-") as root:
        with subprocess.Popen([str(exe), root, "0"], env=dict(os.environ, KV_TOKEN=token),
                              stdout=subprocess.PIPE, text=True) as proc:
            try:
                ready = queue.Queue()
                threading.Thread(target=lambda: ready.put(proc.stdout.readline().strip()),
                                 daemon=True).start()
                try:
                    url = ready.get(timeout=15)
                except queue.Empty:
                    raise RuntimeError("Server startup timed out") from None
                require(url.startswith("http://127.0.0.1:"), "Server failed to start")
                with report.open("x", newline="", encoding="utf-8") as output:
                    benchmark(int(url.rsplit(":", 1)[1]), token, args, output)
            finally:
                if proc.poll() is None:
                    proc.kill()
                proc.wait(timeout=10)
    print(f"HTTP benchmark passed. CSV saved to {report}")


if __name__ == "__main__":
    main()
