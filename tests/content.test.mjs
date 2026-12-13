import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, readdirSync, existsSync } from 'node:fs';
import { productSchema } from '../src/lib/product.ts';
import { subtitleSample } from '../src/lib/subtitles.ts';
import { languages } from '../src/lib/locales.ts';
const files = readdirSync('src/content/tools').filter(f=>f.endsWith('.json'));
const catalog = new Map(files.map(f=>[f.slice(0,-5),JSON.parse(readFileSync('src/content/tools/'+f,'utf8'))]));
const tools = [...catalog.values()];
test('Published tools have unique slugs and complete translations',()=>{
  assert(tools.length>0);
  for(const file of files) assert.match(file,/^[a-z0-9-]+\.json$/);
  for(const t of tools) {
    productSchema.parse(t);
    if(t.tier==='paid') {
      assert.deepEqual(Object.keys(t).sort(),['name','tier','status','published',...languages].sort(),t.name);
      for (const lang of languages) {
        assert.deepEqual(Object.keys(t[lang]),['summary'],t.name+' '+lang);
        assert(t[lang].summary.trim(),t.name+' '+lang);
        if (lang.startsWith('zh')) assert.match(t[lang].summary,/\p{Script=Han}/u);
      }
      assert.equal(new Set(languages.map(lang=>t[lang].summary)).size,languages.length,t.name);
      continue;
    }
    assert.equal(t.tier,'free');
    assert(existsSync('public/'+t.image),t.image);
    for (const lang of languages) {
      const copy=t[lang];
      assert.deepEqual(Object.keys(copy).sort(),Object.keys(t.en).sort(),t.name+' '+lang);
      assert.equal(copy.steps.length,t.en.steps.length,t.name+' '+lang);
      assert.equal(copy.notes.length,t.en.notes.length,t.name+' '+lang);
      if (lang.startsWith('zh')) assert.match(copy.description,/\p{Script=Han}/u);
    }
    assert.equal(new Set(languages.map(lang=>t[lang].description)).size,languages.length,t.name);
    for(const change of t.changes) {
      assert.equal(new Set(languages.map(lang=>change[lang])).size,languages.length,t.name+' '+change.version);
    }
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
test('PageRiff ships no public studies, while TernCue and DemoFrame remain free',()=>{
  assert.equal(catalog.get('pageriff').tier,'paid');
  assert.equal(catalog.get('pageriff').status,'private-beta');
  for(const id of ['terncue','demoframe']) assert.equal(catalog.get(id).tier,'free',id);
  for(const entry of readdirSync('public',{recursive:true,withFileTypes:true})) {
    assert.doesNotMatch(entry.name,/^pageriff(?:[-_.]|$)/i);
  }
});
test('TernCue captions keep cue timing, placement and keyboard shortcuts across languages',()=>{
  const load = tag=>{
    const vtt=readFileSync('public/media/TernCue-demo.'+tag+'.vtt','utf8');
    assert(!vtt.includes('\r'),tag+' should use LF');
    const [header,...blocks]=vtt.trimEnd().split('\n\n');
    assert.equal(header,'WEBVTT');
    return blocks.map(block=>{
      const [timing,...text]=block.split('\n');
      assert.match(timing,/^\d\d:\d\d:\d\d\.\d{3} --> \d\d:\d\d:\d\d\.\d{3} line:/,tag);
      assert(text.join(' ').trim(),tag+' '+timing);
      return {timing,text:text.join(' ')};
    });
  };
  const english=load('en'), simplified=load('zh-Hans');
  const times=cues=>cues.map(cue=>cue.timing.split(' line:')[0]);
  assert.deepEqual(times(english),times(simplified));
  for(const [tag,reference] of [['fr',english],['de',english],['zh-Hant',simplified]]) {
    const captions=load(tag);
    assert.deepEqual(captions.map(c=>c.timing),reference.map(c=>c.timing),tag);
    assert.match(captions[1].text,/Ctrl\+O.*UTF-8/,tag);
    for(const term of ['GitHub','API','TernCue','Windows']) {
      assert(captions.some(c=>c.text.includes(term)),tag+' '+term);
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
test('All bilingual downloads preserve the three original cues and use the same sample as the site',()=>{
  const cues = file=>readFileSync('public/'+file,'utf8').trim().split(/\r?\n\r?\n/).map(block=>block.split(/\r?\n/));
  const source=cues('samples/last-train.srt');
  const translations=new Set();
  for (const lang of languages) {
    const sample=subtitleSample(lang);
    const result=cues(sample.file);
    assert.equal(result.length,3);
    assert.deepEqual(source,result.map(r=>r.slice(0,3)));
    assert(result.every(r=>r.length===4 && r[3].trim()));
    assert.deepEqual(result[1],[sample.number,sample.start+' --> '+sample.end,sample.source,sample.translation]);
    assert.equal(sample.target,lang==='en'?'zh':lang);
    translations.add(sample.translation);
  }
  assert.equal(translations.size,languages.length-1);
});
test('Public repository links point to separate tool repositories',()=>{
  const repos = new Set(['wankun10086/ai-tools-global']);
  for(const t of tools) {
    if(t.status==='private-beta'||t.tier==='paid') continue;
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
