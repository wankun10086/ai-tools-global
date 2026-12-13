import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { once } from 'node:events';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { createAuth } from '../server/auth.mjs';

const origin = 'https://test.example';

// Use a fresh SQLite database per test. Restart only the local service when
// checking persistence. Pass cookies explicitly to simulate separate devices.
async function fixture(t) {
  const directory = mkdtempSync(join(tmpdir(), 'reedbench-auth-'));
  const options = { database: join(directory, 'test.sqlite'), origin, secureCookies: true };
  let app;
  async function close() {
    if (!app) return;
    if (app.server.listening) await new Promise(resolve => app.server.close(resolve));
    await app.close();
    app = undefined;
  }
  t.after(async () => {
    await close();
    rmSync(directory, { recursive: true, force: true, maxRetries: 3 });
  });
  async function start() {
    app = createAuth(options);
    app.server.listen(0, '127.0.0.1');
    await once(app.server, 'listening');
  }
  await start();

  async function request(path, { body, cookie, headers, status, error } = {}) {
    const post = body !== undefined;
    const base = 'http://127.0.0.1:' + app.server.address().port + '/api/auth/';
    const response = await fetch(base + path, {
      method: post ? 'POST' : 'GET',
      redirect: 'error',
      headers: {
        ...(post && { Origin: origin, 'Content-Type': 'application/json' }),
        ...(cookie && { Cookie: cookie }),
        ...headers
      },
      body: post ? JSON.stringify(body) : undefined
    });
    assert.match(response.headers.get('cache-control') ?? '', /\bno-store\b/i, path);
    assert.match(response.headers.get('content-type') ?? '', /^application\/json\b/i, path);
    const result = await response.json();
    if (status) assert.equal(response.status, status, path);
    else assert([200, 201].includes(response.status), path + ' returned ' + response.status);
    if (error) assert.deepEqual(result, { error }, path);
    const setCookie = response.headers.get('set-cookie');
    return { result, setCookie, cookie: setCookie?.split(';')[0] };
  }

  async function administrator() {
    const password = randomUUID();
    await app.createAdmin('owner', password);
    const login = await request('login', { body: { username: 'owner', password } });
    assert.deepEqual(login.result.user, { username: 'owner', role: 'admin', mustChangePassword: false });
    return { ...login, password };
  }

  return { request, administrator, async restart() { await close(); await start(); } };
}

test('There is no public registration or anonymous access to managed accounts', async t => {
  const { request } = await fixture(t);
  const body = { username: 'Reader_01', password: randomUUID() };
  assert.deepEqual((await request('session')).result, { user: null });
  assert.deepEqual((await request('session/')).result, { user: null });
  await request('register/', { body, status: 404 });
  await request('users', { status: 401, error: 'unauthorized' });
  await request('users', { body, status: 401, error: 'unauthorized' });
});

test('Only the administrator can provision users or change access', async t => {
  const { request, administrator } = await fixture(t);
  const { cookie } = await administrator();
  const body = { username: 'Reader_01', password: randomUUID() };
  await request('users', { cookie, body, headers: { Origin: 'https://other.example' }, status: 403 });
  await request('users', { cookie, body, headers: { 'Content-Type': 'text/plain' }, status: 415 });
  await request('users', { cookie, body: { ...body, role: 'admin' }, status: 400 });
  await request('status', { cookie, body: { username: 'owner', enabled: false }, status: 400 });
  await request('users', { cookie, body: { ...body, username: 'x' }, status: 400, error: 'invalid_username' });
  for (const length of [14, 129]) {
    await request('users', {
      cookie, body: { ...body, password: 'x'.repeat(length) }, status: 400, error: 'invalid_password'
    });
  }
  assert.deepEqual((await request('users', { cookie })).result, { users: [] });
  await request('users', { cookie, body });
  await request('users', {
    cookie, body: { ...body, username: 'reader_01' }, status: 409, error: 'username_taken'
  });
  assert.deepEqual((await request('users', { cookie })).result, {
    users: [{ username: 'reader_01', enabled: true, mustChangePassword: true }]
  });
  const first = await request('login', { body });
  assert.deepEqual(first.result.user, { username: 'reader_01', role: 'user', mustChangePassword: true });
  const otherDevice = await request('login', { body });
  assert(otherDevice.cookie && first.cookie && otherDevice.cookie !== first.cookie);
  await request('password', {
    cookie: first.cookie, body: { currentPassword: body.password, newPassword: body.password },
    status: 400, error: 'password_unchanged'
  });
  const newPassword = randomUUID();
  const changed = await request('password', {
    cookie: first.cookie, body: { currentPassword: body.password, newPassword }
  });
  assert.deepEqual(changed.result.user, { ...first.result.user, mustChangePassword: false });
  assert(changed.cookie && changed.cookie !== first.cookie);
  for (const old of [first.cookie, otherDevice.cookie]) {
    assert.equal((await request('session', { cookie: old })).result.user, null);
  }
  await request('users', { cookie: changed.cookie, status: 403, error: 'forbidden' });
  await request('users', { cookie: changed.cookie, body, status: 403, error: 'forbidden' });
  const disable = { username: body.username, enabled: false };
  await request('status', { cookie: changed.cookie, body: disable, status: 403, error: 'forbidden' });
  await request('status', { cookie, body: disable });
  assert.equal((await request('session', { cookie: changed.cookie })).result.user, null);
  await request('login', { body: { ...body, password: newPassword }, status: 401, error: 'invalid_credentials' });
  await request('status', { cookie, body: { ...disable, enabled: true } });
  assert.equal((await request('session', { cookie: changed.cookie })).result.user, null);
  const login = await request('login', { body: { ...body, password: newPassword } });
  assert.deepEqual(login.result.user, changed.result.user);
  assert.deepEqual((await request('users', { cookie })).result, {
    users: [{ username: 'reader_01', enabled: true, mustChangePassword: false }]
  });
});

test('Logout revokes the cookie and accounts survive a service restart', async t => {
  const { request, administrator, restart } = await fixture(t);
  const { result, cookie, setCookie, password } = await administrator();
  assert.match(setCookie, /;\s*HttpOnly\b/i);
  assert.match(setCookie, /;\s*Secure\b/i);
  assert.match(setCookie, /;\s*SameSite=Strict\b/i);
  assert.match(setCookie, /;\s*Path=\/(?:;|$)/i);
  assert.doesNotMatch(setCookie, /;\s*Domain=/i);
  assert.deepEqual((await request('session', { cookie })).result.user, result.user);
  await request('logout', { cookie, body: {} });
  assert.equal((await request('session', { cookie })).result.user, null);
  await request('users', { cookie, status: 401, error: 'unauthorized' });
  await restart();
  await request('login', { body: { username: 'owner', password: randomUUID() }, status: 401, error: 'invalid_credentials' });
  const login = await request('login', { body: { username: 'OWNER', password } });
  assert.deepEqual(login.result.user, result.user);
  assert(login.cookie && login.cookie !== cookie);
  const lifetime = Number(login.setCookie.match(/Max-Age=(\d+)/i)?.[1]);
  assert.equal(lifetime, 12 * 60 * 60);
  const expired = Date.now() + (lifetime + 1) * 1000;
  t.mock.method(Date, 'now', () => expired);
  assert.equal((await request('session', { cookie: login.cookie })).result.user, null);
  await request('users', { cookie: login.cookie, status: 401, error: 'unauthorized' });
});
