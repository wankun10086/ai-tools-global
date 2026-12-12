import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, readdirSync, existsSync } from 'node:fs';
const files = readdirSync('src/content/tools').filter(f=>f.endsWith('.json'));
const tools = files.map(f=>JSON.parse(readFileSync('src/content/tools/'+f,'utf8')));
test('Published tools have unique slugs and complete translations',()=>{
  assert(tools.length>0);
  for(const file of files) assert.match(file,/^[a-z0-9-]+\.json$/);
  for(const t of tools) {
    assert(existsSync('public/'+t.image),t.image);
    assert.deepEqual(Object.keys(t.en).sort(), Object.keys(t.zh).sort());
    assert.match(t.zh.description,/[\u4e00-\u9fff]/);
    assert.equal(t.version,t.changes[0].version);
    assert.equal(new Set(t.changes.map(c=>c.version)).size,t.changes.length);
    if(t.status==='private-beta') {
      assert.equal(t.github,undefined);
      assert.equal(t.asset,undefined);
    } else {
      assert.match(t.github,/^https:\/\/github\.com\/[^/]+\/[^/]+$/);
    }
  }
});
test('Both DemoFrame orientations have web video and poster assets',()=>{
  for(const format of ['landscape','portrait']) {
    const path='public/media/demoframe-'+format;
    assert.equal(readFileSync(path+'.mp4').toString('ascii',4,8),'ftyp');
    assert.equal(readFileSync(path+'.webp').toString('ascii',8,12),'WEBP');
  }
});
test('Bilingual sample keeps cue numbers, timestamps and original text',()=>{
  const load = suffix=>readFileSync('public/samples/last-train'+suffix+'.srt','utf8')
    .trim().split(/\r?\n\r?\n/).map(block=>block.split(/\r?\n/));
  const source=load(''), result=load('.bilingual');
  assert.equal(result.length,3);
  assert.deepEqual(source,result.map(r=>r.slice(0,3)));
  for (const component of ['Film','TernCueProcess']) {
    const demo=readFileSync('src/components/'+component+'.astro','utf8');
    for (const value of [result[1][2],result[1][3],...result[1][1].split(' --> ')]) assert(demo.includes(value));
  }
});
test('Public product does not point to the private site repository',()=>{
  for(const t of tools) assert.notEqual(t.github,'https://github.com/wankun10086/ai-tools-global');
});
