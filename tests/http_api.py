"""Exercise a real loopback server with an isolated database, including process death."""
import concurrent.futures
import http.client
import json
import os
import secrets
import subprocess
import sys
import tempfile
from contextlib import contextmanager

token = secrets.token_hex(32)
env = dict(os.environ, KV_TOKEN=token)


@contextmanager
def running(root):
    proc = subprocess.Popen([sys.argv[1], root, "0"], env=env, stdout=subprocess.PIPE, text=True)
    try:
        url = proc.stdout.readline().strip()
        assert url.startswith("http://127.0.0.1:"), url
        yield int(url.split(":")[-1])
    finally:
        if proc.poll() is None:
            proc.kill()
        proc.wait(timeout=5)
        proc.stdout.close()


def call(method, path, status, body=None, auth=token, mime="application/json"):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    try:
        headers = {"Content-Type": mime}
        if auth:
            headers["Authorization"] = "Bearer " + auth
        conn.request(method, path, body, headers)
        res = conn.getresponse()
        data = res.read()
        assert res.status == status, (method, path, res.status, data[:100])
        if data and res.status == 200:
            return json.loads(data)
    finally:
        conn.close()


key = "/v1/kv/customer:1"
record = {"name":"Umesh", "details":[True, None, "Pune ☕"]}
with tempfile.TemporaryDirectory() as root:
    with running(root) as port:
        assert call("GET", "/health", 200, auth=None)["status"] == "ok"
        call("GET", key, 401, auth=None)
        call("POST", "/v1/admin/compact", 401, auth="bad")
        call("PUT", key, 415, "{}", mime="text/plain")
        for bad in ("{", "{}", "["*50 + "]"*50):
            call("PUT", key, 400, bad)
        call("PUT", key, 413, "x"*65537)
        call("GET", key, 404)
        call("PUT", key, 204, json.dumps({"value":record}))
    with running(root) as port:
        assert call("GET", key, 200)["value"] == record
        call("POST", "/v1/admin/flush", 204)
        call("PUT", key, 204, '{"value":49}')
        call("GET", "/v1/scan", 400)
        assert call("GET", "/v1/scan?prefix=customer:", 200)["items"] == [{"key":"customer:1","value":49}]
        def roundtrip(i):
            path = "/v1/kv/item:" + str(i)
            call("PUT", path, 204, json.dumps({"value":i}))
            assert call("GET", path, 200)["value"] == i
        with concurrent.futures.ThreadPoolExecutor(6) as pool:
            list(pool.map(roundtrip, range(101)))
        call("GET", "/v1/scan?prefix=item:", 422)
        call("DELETE", key, 204)
        call("POST", "/v1/admin/compact", 204)
        assert call("GET", "/v1/stats", 200)["table_records"] == 101
    with running(root) as port:
        call("GET", key, 404)
        assert call("GET", "/v1/kv/item:99", 200)["value"] == 99
print("HTTP checks passed, including recovery and concurrent clients")
