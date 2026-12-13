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
async function fixture(t, paidProjects = ['pageriff']) {
  const directory = mkdtempSync(join(tmpdir(), 'reedbench-auth-'));
  const options = {
    database: join(directory, 'test.sqlite'), origin, secureCookies: true, paidProjects,
    async serveContent(req, res, project) {
      res.end(JSON.stringify({ project, path: req.url, range: req.headers.range }));
    }
  };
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
    if (Array.isArray(status)) assert(status.includes(response.status), path + ' returned ' + response.status);
    else if (status) assert.equal(response.status, status, path);
    else assert([200, 201].includes(response.status), path + ' returned ' + response.status);
    if (error) assert.deepEqual(result, { error }, path);
    const setCookie = response.headers.get('set-cookie');
    return { result, setCookie, cookie: setCookie?.split(';')[0], status: response.status };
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

test('Registration signs in a regular user and keeps user records and paid resources private', async t => {
  const { request } = await fixture(t);
  const body = { username: 'Reader_01', password: randomUUID() };
  assert.deepEqual((await request('session')).result, { user: null });
  assert.deepEqual((await request('session/')).result, { user: null });
  assert.deepEqual((await request('catalog/')).result, { projects: ['pageriff'] });
  for (const path of ['users', 'access/', 'requests/', 'billing/', 'content/pageriff/en/', 'media/pageriff/clip.mp4']) {
    await request(path, { status: 401, error: 'unauthorized' });
  }
  await request('users', { body, status: 401, error: 'unauthorized' });
  await request('register/', { body: { ...body, role: 'admin' }, status: 400, error: 'invalid_request' });
  await request('register/', { body, headers: { Origin: 'https://other.example' }, status: 403 });
  await request('register/', { body: { ...body, username: '_test' }, status: 400, error: 'invalid_username' });
  await request('register/', { body: { ...body, password: '' }, status: 400, error: 'invalid_password' });
  const attempts = await Promise.all([body.username, body.username.toLowerCase()].map(username =>
    request('register/', { body: { ...body, username }, status: [200, 409] })
  ));
  const [created, duplicate] = attempts.sort((a,b) => a.status - b.status);
  assert.deepEqual(duplicate.result, { error: 'username_taken' });
  assert.deepEqual(created.result, { user: { username: 'reader_01', role: 'user', mustChangePassword: false } });
  assert.deepEqual((await request('session/', { cookie: created.cookie })).result, created.result);
  await request('users/', { cookie: created.cookie, status: 403 });
});

test('Only the administrator can provision temporary passwords or disable accounts', async t => {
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
  for (const path of ['billing/', 'access/', 'content/pageriff/en/']) {
    await request(path, { cookie: first.cookie, status: 403, error: 'forbidden' });
  }
  await request('request/', { cookie: first.cookie, body: { project: 'pageriff' }, status: 403 });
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

test('Only administrators can set payment details and sharing a checkout link never grants access', async t => {
  const { request, administrator, restart } = await fixture(t);
  const { cookie: admin } = await administrator();
  const { cookie } = await request('register/', { body: { username: 'reader', password: randomUUID() } });
  const project = 'pageriff';
  const empty = { project, price: '', instructions: '', checkout: '' };
  const details = { project, price: 'USD 19', instructions: 'Include the receipt number.', checkout: 'https://buy.stripe.com/Example_123' };
  assert.deepEqual((await request('billing/', { cookie })).result, { billing: [empty] });
  await request('billing/', { cookie, body: details, status: 403, error: 'forbidden' });
  await request('billing/', { cookie: admin, body: { ...details, project: 'free' }, status: 400, error: 'invalid_project' });
  for (const invalid of [{ price: '' }, { instructions: 'line\nbreak' }, { checkout: 'https://other.example' }]) {
    await request('billing/', { cookie: admin, body: { ...details, ...invalid }, status: 400, error: 'invalid_request' });
  }
  await request('billing/', { cookie: admin, body: { ...details, price: ' USD 19 ' } });
  await restart();
  assert.deepEqual((await request('billing/', { cookie })).result, { billing: [details] });
  assert.deepEqual((await request('access/', { cookie })).result, { access: [] });
  await request('content/pageriff/en/', { cookie, status: 403 });
  await request('billing/', { cookie: admin, body: empty });
  assert.deepEqual((await request('billing/', { cookie })).result, { billing: [empty] });
});

test('Reviews are specific to a user, project and request revision, including after restart and revocation', async t => {
  const { request, administrator, restart } = await fixture(t, ['pageriff', 'another']);
  const { cookie: admin } = await administrator();
  const signup = username => request('register/', { body: { username, password: randomUUID() } });
  const { cookie } = await signup('reader');
  const { cookie: other } = await signup('another-user');
  const project = 'pageriff';
  const body = { project };
  const entries = async () => (await request('requests/', { cookie: admin })).result.requests;
  const review = (id, decision, status = 200) => request('review/', { cookie: admin, body: { id, decision }, status });
  const access = async account => (await request('access/', { cookie: account })).result.access;
  const content = 'content/pageriff/zh-hant/';
  const media = 'media/pageriff/sample.mp4';

  assert.deepEqual((await access(admin)).map(row => [row.project, row.status]), [['pageriff', 'approved'], ['another', 'approved']]);
  assert.equal((await request(content, { cookie: admin })).result.project, project);
  await request('request/', { cookie: admin, body, status: 403 });
  await request('requests/', { cookie, status: 403 });
  await request('request/', { cookie, body: { project: 'free' }, status: 400, error: 'invalid_project' });
  await request('request/', { cookie, body: { ...body, username: 'another-user' }, status: 400 });
  for (const note of [null, 1, 'line\nbreak', 'a'.repeat(121)]) {
    await request('request/', { cookie, body: { ...body, note }, status: 400, error: 'invalid_request' });
  }
  await request('request/', { cookie, body });
  const [first] = await entries();
  assert(first.id > 0 && Number.isSafeInteger(first.id) && first.updatedAt > 0);
  assert.deepEqual(first, {
    id: first.id, username: 'reader', project, status: 'pending', note: '', updatedAt: first.updatedAt
  });
  await request('request/', { cookie, body, status: 409, error: 'conflict' });
  await request(content, { cookie, status: 403 });
  await review(first.id, 'revoked', 409);
  await review(first.id, 'pending', 400);
  await request('review/', { cookie, body: { id: first.id, decision: 'approved' }, status: 403 });

  const updated = { project, note: '  order 47  ' };
  await request('reference/', { cookie: other, body: updated, status: 409 });
  await request('reference/', { cookie, body: updated });
  const revised = await entries();
  assert.equal(revised.length, 1);
  assert.equal(revised[0].note, 'order 47');
  assert(revised[0].id > first.id);
  await review(first.id, 'approved', 409);
  await review(revised[0].id, 'rejected');
  await review(revised[0].id, 'approved', 409);
  await request('request/', { cookie, body: updated });
  const [next] = await entries();
  assert(next.id > revised[0].id);
  assert.equal(next.note, 'order 47');
  await review(next.id, 'approved');
  await restart();

  const [approved] = await entries();
  assert.deepEqual(await access(cookie), [{ project, status: 'approved', updatedAt: approved.updatedAt }]);
  assert.deepEqual(await access(other), []);
  await request('request/', { cookie, body, status: 409 });
  await request('reference/', { cookie, body: updated, status: 409 });
  await request(content, { cookie: other, status: 403 });
  await request(media, { cookie: other, status: 403 });
  await request('content/another/en/', { cookie, status: 403 });
  assert.equal((await request(content, { cookie })).result.project, project);
  const range = 'bytes=0-31';
  assert.deepEqual((await request(media, { cookie, headers: { Range: range } })).result,
    { project, path: '/api/auth/' + media, range });
  await review(next.id, 'rejected', 409);
  await review(next.id, 'revoked');
  await request(content, { cookie, status: 403 });
  await request(media, { cookie, status: 403 });
  assert.equal((await access(cookie))[0].status, 'revoked');
  await request('request/', { cookie, body });
  const [last] = await entries();
  assert(last.id > next.id);
  assert.equal(last.status, 'pending');
  await review(next.id, 'approved', 409);
});
