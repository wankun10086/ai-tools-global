// Run after a production deployment. A build or a GitHub Pages preview must not depend on the VPS.
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { join, relative, sep } from 'node:path';
import { setTimeout as wait } from 'node:timers/promises';
import { load } from 'cheerio';
import { languages, langTag, prefix } from '../src/lib/locales.ts';

const origin = 'https://reedbench.20264096.xyz';
const files = readdirSync('dist', { recursive: true, withFileTypes: true })
  .filter(entry => entry.isFile())
  .map(entry => relative('dist', join(entry.parentPath, entry.name)).split(sep).join('/'))
  .filter(path => path !== '_headers');
const homepages = new Map(languages.map(lang => [prefix(lang) + 'index.html', lang]));
for (const file of homepages.keys()) assert(files.includes(file), 'Missing production homepage ' + file);
assert(readFileSync('dist/robots.txt', 'utf8').includes('Sitemap: ' + origin + '/sitemap-index.xml'),
  'Expected the production dist directory. Check SITE_URL and INDEX_SITE.');

async function request(url, headers = {}) {
  for (let attempt = 0; ; attempt++) {
    try {
      const response = await fetch(url, {
        headers: { 'User-Agent': 'Reedbench-Deployment-Check/1.0', ...headers },
        redirect: 'manual', signal: AbortSignal.timeout(20000)
      });
      if (response.status < 500 || attempt === 2) return response;
      await response.body?.cancel();
    } catch (error) {
      if (attempt === 2) throw new Error('Connection failed: ' + url, { cause: error });
    }
    await wait(1000 * (attempt + 1));
  }
}

const redirect = await request('http://reedbench.20264096.xyz/zh/?check=1');
assert([301, 308].includes(redirect.status), 'Expected a permanent HTTPS redirect');
assert.equal(redirect.headers.get('location'), origin + '/zh/?check=1');
await redirect.body?.cancel();

// The read-only check uses no credentials and must never create or reuse a session.
const session = await request(origin + '/api/auth/session/');
assert.equal(session.status, 200, 'Account service unavailable');
assert.match(session.headers.get('content-type') || '', /^application\/json\b/i);
assert.match(session.headers.get('cache-control') || '', /\bno-store\b/i);
assert(!session.headers.has('set-cookie'), 'Anonymous check unexpectedly set a cookie');
const anonymous = await session.json();
assert(anonymous?.user === null && Object.keys(anonymous).length === 1, 'Expected anonymous session');

// The server only lists projects whose private manifests and images loaded successfully.
const home = load(readFileSync('dist/index.html', 'utf8'));
const paid = home('a[data-paid-project]').toArray().map(el => home(el).attr('data-paid-project')).sort();
const catalog = await request(origin + '/api/auth/catalog/');
assert.equal(catalog.status, 200, 'Private project catalog unavailable');
assert.match(catalog.headers.get('cache-control') || '', /\bno-store\b/i);
assert.deepEqual((await catalog.json()).projects.sort(), paid, 'Project catalog differs from website');
async function checkLocked(path) {
  const response = await request(origin + '/api/auth/' + path + '/');
  await response.body?.cancel();
  assert.equal(response.status, 401, 'Expected signed-out access denial for ' + path);
  assert.match(response.headers.get('cache-control') || '', /\bno-store\b/i);
  assert.match(response.headers.get('content-type') || '', /^application\/json\b/i);
}
for (const project of paid) {
  await Promise.all(languages.map(lang => checkLocked('content/' + project + '/' + lang)));
  await checkLocked('media/' + project + '/cinema.webp');
}

async function checkFile(file) {
  const url = origin + '/' + file.replace(/(^|\/)index\.html$/, '$1');
  const response = await request(url);
  assert.equal(response.status, 200, url + ' returned ' + response.status);
  assert(response.headers.has('cf-ray'), 'No Cloudflare response header: ' + url);
  const type = response.headers.get('content-type')?.split(';')[0];
  if (file.endsWith('.html')) {
    assert.equal(type, 'text/html', url);
    assert.match(response.headers.get('cache-control') || '', /\bno-transform\b/i, url);
    assert.doesNotMatch(response.headers.get('x-robots-tag') || '', /\bnoindex\b/i, url);
  }
  if (file.endsWith('.css')) assert.equal(type, 'text/css', url);
  if (file.endsWith('.vtt')) assert.equal(type, 'text/vtt', url);
  const expected = readFileSync(join('dist', file));
  const actual = await response.bytes();
  assert(expected.equals(actual), 'File differs: ' + url);
  if (homepages.has(file)) {
    const lang = homepages.get(file);
    const $ = load(Buffer.from(actual).toString('utf8'));
    assert.equal($('button.account-trigger[aria-controls="account"]').length, 1, url);
    assert.equal($('dialog#account input[autocomplete="current-password"]').length, 1, url);
    assert.equal($('dialog#account button.account-switch[type="button"]').length, 1, url);
    assert.equal($('html').attr('lang'), langTag(lang), url);
    assert.equal($('link[rel=canonical]').attr('href'), url, url);
    assert.equal($('link[hreflang="x-default"]').attr('href'), origin + '/', url);
    for (const other of languages) {
      assert.equal($('a[data-switch][hreflang="' + langTag(other) + '"]').attr('href'), '/' + prefix(other), url);
    }
  }
  if (file.endsWith('.mp4')) {
    assert.equal(type, 'video/mp4', url);
    const end = Math.min(1024, expected.length) - 1;
    const partial = await request(url, { Range: 'bytes=0-1023' });
    assert.equal(partial.status, 206, url);
    assert.equal(partial.headers.get('content-range'), 'bytes 0-' + end + '/' + expected.length, url);
    assert(expected.subarray(0, 1024).equals(await partial.bytes()), 'Range differs: ' + url);
  }
}

for (let i = 0; i < files.length; i += 4) {
  await Promise.all(files.slice(i, i + 4).map(checkFile));
}
const pages = files.filter(file => file.endsWith('.html')).length;
console.log(`Verified HTTPS redirect, sign-up, anonymous session, ${paid.length} restricted projects, ${files.length} files including ${pages} pages (${languages.map(langTag).join(', ')}), and video ranges at ${origin}`);
