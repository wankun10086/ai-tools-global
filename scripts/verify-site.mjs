import { readFileSync, existsSync, readdirSync } from 'node:fs';
import { join, relative, sep } from 'node:path';
import assert from 'node:assert/strict';
import { load } from 'cheerio';

const dist = 'dist';
const location = new URL(process.env.SITE_URL || process.env.CF_PAGES_URL || 'http://localhost:4321/');
const base = location.pathname.replace(/\/?$/, '/');
const outputs = readdirSync(dist, {recursive:true,withFileTypes:true})
  .filter(f=>f.isFile()).map(f=>relative(dist,join(f.parentPath,f.name)).split(sep).join('/'));
const paths = new Set(outputs);
let links = 0;
const html = outputs.filter(f=>f.endsWith('.html'));
assert(html.length>=14,'Missing translated pages');
assert(paths.has('sitemap-index.xml') && paths.has('robots.txt'));
for (const path of outputs) {
  assert(!/(^|\/)(\.env|\.git|docs\/|src\/|node_modules\/)|\.(?:map|cs|md|ts|json|csv|ps1)$/i.test(path), 'Unexpected artifact: '+path);
  if(!path.endsWith('.html')) continue;
  const output = readFileSync(join(dist,path),'utf8');
  const $ = load(output);
  const current = new URL(base+path.replace(/index\.html$/,''), location.origin);
  assert.equal($('link[rel=canonical]').attr('href'),current.href,path);
  assert.equal($('h1').length,1,path);
  assert.equal($('html').attr('lang'),path.startsWith('zh/')?'zh-Hans':'en',path);
  assert.equal($('link[hreflang]').length,3,path);
  assert.equal($('[data-switch]').length,2,path);
  if (process.env.INDEX_SITE !== 'true') assert.equal($('meta[name=robots]').attr('content'),'noindex',path);
  if (path.includes('tools/')) {
    const schema = JSON.parse($('script[type="application/ld+json"]').text());
    assert.equal(schema.downloadUrl,$('.download').attr('href'));
  }
  assert(!output.includes('localhost:4321') || location.hostname==='localhost',path+' contains a development address');
  for (const el of $('a, img, link, script[src], video, source, track')) {
    for (const val of [$(el).attr('href'),$(el).attr('src'),$(el).attr('poster'), ...($(el).attr('srcset')||'').split(',').map(s=>s.trim().split(' ')[0])]) {
      if (!val || val.startsWith('data:')) continue;
      const url = new URL(val,current);
      if (url.origin!==location.origin) {
        assert.equal(url.protocol,'https:',val);
        continue;
      }
      assert(url.pathname.startsWith(base),path+' wrong deployment prefix: '+val);
      const filename = decodeURIComponent(url.pathname.slice(base.length))+(url.pathname.endsWith('/')?'index.html':'');
      assert(paths.has(filename),path+' missing target: '+val);
      if (url.hash && $(el).is('a')) {
        const target = load(readFileSync(join(dist,filename),'utf8'));
        assert(target(url.hash).length, 'Missing anchor: '+val);
      }
      links++;
    }
  }
}
assert(existsSync('dist/media/train.webp'));
console.log('Verified '+html.length+' pages and '+links+' internal references at '+base);
