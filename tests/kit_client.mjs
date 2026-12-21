// Exercise the archived example and collection request definitions on a fresh port.
import { spawn, execFileSync } from 'node:child_process';
import { randomBytes, randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { createInterface } from 'node:readline';
import assert from 'node:assert/strict';

const token = randomBytes(32).toString('hex');
const env = {...process.env, KV_TOKEN: token};
const child = spawn(process.platform === 'win32' ? './kv-server.exe' : './kv-server',
  ['data/client', '0'], {env, stdio: ['ignore', 'pipe', 'inherit']});
const timeout = setTimeout(() => child.kill(), 30000);
try {
  const lines = createInterface({input: child.stdout});
  const {value: url} = await lines[Symbol.asyncIterator]().next();
  assert.match(url, /^http:\/\/127\.0\.0\.1:\d+$/);
  env.KV_PORT = new URL(url).port;
  execFileSync(process.execPath, ['examples/shop.mjs'], {env, stdio: 'inherit', timeout: 15000});
  const id = randomUUID();
  for (const [file, expected] of [['Connection', [200,401,200]], ['Inventory', [404,204,200,204,200,204,404]]]) {
    const items = JSON.parse(readFileSync('examples/postman/' + file + '.postman_collection.json')).item;
    assert.equal(items.length, expected.length);
    for (const [i, {request:r}] of items.entries()) {
      const headers = Object.fromEntries((r.header || []).map(h => [h.key,h.value]));
      if (r.auth.type === 'bearer') {
        assert.equal(r.auth.bearer[0].value, '{{vault:KV_TOKEN}}');
        headers.Authorization = 'Bearer ' + token;
      }
      assert.ok(r.url.startsWith('http://127.0.0.1:4080/'));
      const path = r.url.slice('http://127.0.0.1:4080'.length).replace('{{demoId}}', id);
      const res = await fetch(url + path, {method:r.method, headers, body:r.body?.raw,
        redirect:'error', signal:AbortSignal.timeout(5000)});
      assert.equal(res.status, expected[i], file + ' request ' + (i+1));
      const body = await res.text();
      if (file === 'Inventory' && res.status === 200)
        assert.equal(JSON.parse(body).value.stock, i === 2 ? 50 : 49);
    }
  }
  console.log('Packaged client and collection requests passed');
} finally {
  clearTimeout(timeout);
  child.kill();
}
