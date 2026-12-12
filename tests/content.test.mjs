import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, readdirSync, existsSync } from 'node:fs';
import sharp from 'sharp';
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
      assert.equal(t.webUrl,undefined);
    } else {
      assert.match(t.github,/^https:\/\/github\.com\/[^/]+\/[^/]+$/);
    }
  }
});
test('PageRiff has five different full-size WebP studies and a bilingual web listing',async()=>{
  const listing=JSON.parse(readFileSync('src/content/tools/pageriff.json','utf8'));
  assert.equal(listing.type,'web');
  assert.equal(listing.image,'media/pageriff-cinema.webp');
  for(const copy of [listing.en,listing.zh]) assert(copy.steps.join(' ').includes('MCP'));
  const studies=[];
  for(const style of ['cinema','swiss','code','editorial','demo']) {
    const data=readFileSync('public/media/pageriff-'+style+'.webp');
    const {width,height,format}=await sharp(data).metadata();
    assert.deepEqual([width,height,format],[1200,800,'webp'],style);
    assert(!studies.some(previous=>previous.equals(data)),style+' duplicates an earlier study');
    studies.push(data);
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
test('Each public tool has its own repository, separate from the website',()=>{
  const repos = new Set(['wankun10086/ai-tools-global']);
  for(const t of tools) {
    if(t.status==='private-beta') continue;
    const repo = new URL(t.github).pathname.slice(1).toLowerCase().replace(/\.git$/, '');
    assert(!repos.has(repo), t.name+' must use its own GitHub repository');
    repos.add(repo);
  }
});
test('Tool projects stay outside the website checkout',()=>{
  if(!existsSync('apps')) return;
  for(const entry of readdirSync('apps',{withFileTypes:true})) {
    const dir = 'apps/'+entry.name;
    assert(entry.isDirectory(), 'Unexpected entry: '+dir);
    // Old checkouts may still have ignored, local build outputs.
    const source = readdirSync(dir).filter(name=>name!=='build' && name!=='dist');
    assert.deepEqual(source, [], 'Move '+dir+' to its own repository');
  }
});
