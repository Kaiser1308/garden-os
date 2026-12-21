// Run after building simulation/out/web-server. Only talks to its own loopback fixture.
import test from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';

test('operator can stop both zones, anonymous callers cannot, only admin can unlock', { timeout: 15000 }, async t => {
  const server = spawn('simulation/out/web-server', ['18097']);
  t.after(() => server.kill());
  const [ready] = await Promise.race([
    once(server.stdout, 'data'),
    once(server, 'exit').then(() => { throw Error('loopback server exited before startup'); }),
  ]);
  const [, url, admin, password, operator] = /^(http:\/\/127\.0\.0\.1:\d+)  \((\w+) \/ ([^,]+), (\w+) \//.exec(String(ready));
  async function call(path, token, body, expected = 200) {
    const headers = { 'Content-Type': 'application/json', Connection: 'close' };
    if (token) headers.Authorization = 'Bearer ' + token;
    const response = await fetch(url + '/api/v1/' + path, {
      method: body ? 'POST' : 'GET', body: JSON.stringify(body), headers,
    });
    assert.equal(response.status, expected, path);
    return (await response.json()).data;
  }
  const login = async username => (await call('auth/login', null, { username, password })).token;
  const a = await login(admin), o = await login(operator);
  await call('system/unlock', o, {}, 403);
  await call('system/unlock', a, {});
  for (const { id } of (await call('zones', o)).zones)
    await call('irrigation/start', o, { zone_id: id, duration_sec: 20 }, 202);
  await call('system/stop', null, {}, 401);
  const before = await call('system/status', o);
  assert.ok(before.active_task);
  assert.equal(before.queued, 1);
  await call('system/stop', o, {});
  await call('system/stop', o, {});
  const after = await call('system/status', o);
  assert.equal(after.mode, 'locked');
  assert.equal(after.active_task, null);
  assert.equal(after.queued, 0);
});
