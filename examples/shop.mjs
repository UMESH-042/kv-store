// Node 20+. Import request() into your backend or run this example directly.
import { randomUUID } from 'node:crypto';
import { pathToFileURL } from 'node:url';
import assert from 'node:assert/strict';

export async function request(method, path, body) {
  const token = process.env.KV_TOKEN;
  if (!token) throw new Error('Set KV_TOKEN in the backend environment');
  const port = Number(process.env.KV_PORT || 4080);
  if (!Number.isInteger(port) || port < 1 || port > 65535) throw new Error('Invalid port');
  if (typeof path !== 'string' || !path.startsWith('/v1/')) throw new Error('Expected a /v1/ API path');
  const response = await fetch('http://127.0.0.1:' + port + path, {
    method, redirect: 'error', signal: AbortSignal.timeout(5000),
    headers: {Authorization: 'Bearer ' + token, 'Content-Type': 'application/json'},
    body: body === undefined ? undefined : JSON.stringify(body)
  });
  if (!response.ok) {
    const error = new Error('KV-Store HTTP ' + response.status);
    error.status = response.status;
    throw error;
  }
  return response.status === 204 ? undefined : response.json();
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const key = 'demo:' + randomUUID();
  const path = '/v1/kv/' + key;
  const customer = {name: 'Umesh', city: 'Pune'};
  await request('PUT', path, {value: customer});
  const result = await request('GET', path);
  assert.deepEqual(result.value, customer);
  console.log(result);
  await request('DELETE', path);
  await assert.rejects(request('GET', path), {status: 404});
  console.log('Shop API demo passed');
}
