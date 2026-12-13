import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { once } from 'node:events';
import { linkSync, mkdirSync, mkdtempDisposableSync, symlinkSync, truncateSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import sharp from 'sharp';
import { createAuth } from '../server/auth.mjs';
import { loadLibrary } from '../server/library.mjs';

// Synthetic text and a generated swatch keep tests independent of all private files.
async function fixture(t) {
  const directory = mkdtempDisposableSync(join(tmpdir(), 'reedbench-library-'));
  t.after(() => directory.remove());
  const root = join(directory.path, 'library');
  const project = 'sample-project';
  const folder = join(root, project);
  mkdirSync(folder, {recursive:true});
  const image = await sharp({create:{width:4,height:4,channels:3,background:'red'}}).webp().toBuffer();
  writeFileSync(join(folder, 'tile.webp'), image);
  const pages = Object.fromEntries(['en','fr','de','zh','zh-hant'].map(lang=>[lang, {
    headline: lang, description: 'Demo', steps: ['Step'], notes: ['Note'],
    guide: ['Guide','One','Two','Three','Four'],
    studies: [{id:'tile',label:'Sample',alt:'Red tile',lesson:'Example',file:'tile.webp'}]
  }]));
  const save = () => writeFileSync(join(folder,'content.json'), JSON.stringify(pages));
  save();
  return {root, project, folder, image, pages, save};
}

test('Private HTTP responses contain just the requested translation or an explicitly listed WebP', async t => {
  const {root, project, folder, image, pages} = await fixture(t);
  writeFileSync(join(folder, 'unlisted.webp'), image);
  const origin = 'https://test.example';
  const app = createAuth({database:':memory:', origin, ...loadLibrary(root)});
  app.server.listen(0, '127.0.0.1');
  await once(app.server, 'listening');
  t.after(async () => {
    await new Promise(resolve=>app.server.close(resolve));
    app.close();
  });
  const url = 'http://127.0.0.1:' + app.server.address().port + '/api/auth/';
  const media = 'media/' + project + '/';
  assert.equal((await fetch(url + media + 'tile.webp')).status, 401);
  const credentials = {username:'owner', password:randomUUID()};
  await app.createAdmin(credentials.username, credentials.password);
  const response = await fetch(url + 'login/', {
    method:'POST', headers:{Origin:origin,'Content-Type':'application/json'}, body:JSON.stringify(credentials)
  });
  assert.equal(response.status, 200);
  const Cookie = response.headers.get('set-cookie').split(';')[0];
  async function get(path, status = 200) {
    const res = await fetch(url + path, {headers:{Cookie}, redirect:'error'});
    assert.equal(res.status, status, path);
    assert.match(res.headers.get('cache-control'), /\bprivate\b.*\bno-store\b/);
    return res;
  }
  for (const [language, page] of Object.entries(pages)) {
    const res = await get('content/' + project + '/' + language + '/');
    assert.match(res.headers.get('content-type'), /^application\/json/);
    assert.deepEqual(await res.json(), page);
  }
  for (const suffix of ['', '/']) {
    const res = await get(media + 'tile.webp' + suffix);
    assert.equal(res.headers.get('content-type'), 'image/webp');
    assert(image.equals(await res.bytes()));
  }
  await get(media + 'unlisted.webp', 404);
  await get(media + 'content.json/', 404);
  await get('content/' + project + '/es/', 404);
});

test('A missing volume has no paid projects and malformed projects fail closed', async t => {
  const {root, folder, pages, save} = await fixture(t);
  assert.deepEqual(loadLibrary(join(root,'missing')).paidProjects, []);
  delete pages.de;
  save();
  assert.throws(() => loadLibrary(root), /Invalid private/);
  pages.de = structuredClone(pages.en);
  for (const file of ['../tile.webp', 'tile.png', 'missing.webp']) {
    pages.en.studies[0].file = file;
    save();
    assert.throws(() => loadLibrary(root), /Invalid private/);
  }
  pages.en.studies[0].file = 'tile.webp';
  save();
  const path = join(folder, 'tile.webp');
  writeFileSync(path, 'not a picture');
  assert.throws(() => loadLibrary(root), /Invalid private/);
  truncateSync(path, 8 * 1024 * 1024 + 1);
  assert.throws(() => loadLibrary(root), /Invalid private/);
});

test('Directory links and linked media are rejected before content is served', async t => {
  const {root, folder} = await fixture(t);
  const alias = join(root, '..', 'linked-library');
  symlinkSync(root, alias, 'junction');
  assert.throws(() => loadLibrary(alias), /Invalid private/);
  linkSync(join(folder,'tile.webp'), join(folder,'linked.webp'));
  assert.throws(() => loadLibrary(root), /Invalid private/);

  const another = await fixture(t);
  symlinkSync(folder, join(another.root,'linked-project'), 'junction');
  assert.throws(() => loadLibrary(another.root), /Invalid private/);
});
