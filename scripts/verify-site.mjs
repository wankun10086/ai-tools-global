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
const products = readdirSync('src/content/tools').filter(f=>f.endsWith('.json')).map(file=>({
  id:file.slice(0,-5), ...JSON.parse(readFileSync(join('src/content/tools',file),'utf8'))
}));
function verifyStudies(entry,path) {
  const studies=entry.find('.studies');
  assert(studies.find('fieldset legend').text().includes('TernCue'),path);
  const items=studies.find('input[type=radio][name=pageriff-study]');
  assert.equal(items.length,5,path);
  assert.equal(items.filter('[checked]').length,1,path);
  assert.equal(items.filter('[checked]').attr('value'),'cinema',path);
  for(const id of ['cinema','swiss','code','editorial','demo']) {
    const image=base+'media/pageriff-'+id+'.webp';
    const radio=items.filter('[value="'+id+'"]');
    assert.equal(radio.length,1,path);
    const label=studies.find('label[for="'+radio.attr('id')+'"]');
    assert(label.text().trim().length>0,path);
    const lesson=label.next('.lesson');
    assert.equal(lesson.attr('data-for'),id,path);
    assert(lesson.text().trim().length>20,path);
    assert.equal(label.find('img').attr('src'),image,path);
    const frame=studies.find('#'+radio.attr('aria-controls'));
    assert.equal(frame.attr('href'),image,path);
    assert.equal(frame.find('img').first().attr('src'),image,path);
    assert(frame.find('img').first().attr('alt').includes('TernCue'),path);
  }
}
for(const prefix of ['', 'zh/']) {
  const home = load(readFileSync(join(dist,prefix,'index.html'),'utf8'));
  const updates = load(readFileSync(join(dist,prefix,'updates/index.html'),'utf8'));
  assert.equal(home('#tools .lead').length,products.length);
  assert.equal(home('#tools h1').text(),prefix?'解决那些不得不做、却总在重复的工作。':'Small tools for the repetitive work nobody enjoys.');
  for(const {id,name,status} of products) {
    const path=prefix+'tools/'+id+'/';
    assert(paths.has(path+'index.html'),path);
    const link='a[href="'+base+path+'"]';
    const entry=home('#tools #'+id+' .lead');
    assert.equal(entry.find('h2 '+link).text(),name,path);
    assert(entry.find('figure').length && entry.find('.primary').length,path);
    if(products.length<6) assert(home('.tool-index a[href="#'+id+'"]').length,path);
    if(status==='private-beta') {
      assert.equal(entry.find('.download, .guide, .launch, [download], a[href*="github.com"]').length,0,path);
      assert.equal(entry.find('.primary').attr('href'),base+path,path);
    }
    if(id==='pageriff') verifyStudies(entry,path);
    if(id==='demoframe') {
      assert.equal(entry.find('video[controls] source').length,2,path);
      assert.equal(entry.find('button[aria-pressed=true]').length,1,path);
    }
    if(id==='terncue') {
      assert.equal(entry.find('button[data-mode]').length,2,path);
      assert(entry.find('a[href="'+base+path+'#how-it-works"]').length,path);
      const detail=load(readFileSync(join(dist,path,'index.html'),'utf8'));
      assert.equal(detail('#how-it-works input[type=radio]').length,3,path);
    }
    assert(updates('.changes '+link).length,'Missing from updates: '+path);
  }
}
assert(html.length>=2*(6+products.length),'Missing translated pages');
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
    const tool = products.find(t=>path.endsWith('tools/'+t.id+'/index.html'));
    assert(tool,path);
    const schema = JSON.parse($('script[type="application/ld+json"]').text());
    assert.equal(schema.name,tool.name);
    assert.equal(schema['@type'],tool.type==='template'?'DigitalDocument':tool.type==='web'?'WebApplication':'SoftwareApplication',path);
    assert.equal($('meta[property="og:image"]').attr('content'),location.origin+base+tool.image);
    if(tool.status==='private-beta') {
      assert(!['downloadUrl','contentUrl','usageInfo','sameAs','offers'].some(key=>key in schema),path);
      assert.equal($('main .download, main .launch, main .guide, main a[href*="github.com"], main [download]').length,0,path);
    } else if(tool.webUrl) {
      assert.equal(schema.sameAs,tool.webUrl,path);
      assert.equal($('main .launch').attr('href'),tool.webUrl,path);
      assert.equal($('main .resources a[href$="#installation"]').attr('href'),tool.github+'#installation',path);
    } else if(!tool.asset) {
      assert.equal(schema.usageInfo,tool.github+'#installation',path);
      assert.equal($('main .guide').attr('href'),schema.usageInfo,path);
    } else {
      const file = tool.github+'/releases/download/'+tool.version+'/'+tool.asset;
      assert.equal(schema[tool.type==='template'?'contentUrl':'downloadUrl'],file,path);
      assert.equal($('main .download').attr('href'),file,path);
    }
    if(tool.id==='pageriff') {
      verifyStudies($('main .lead'),path);
      const prefix=path.startsWith('zh/')?'zh/':'';
      assert.equal($('main a[href="'+base+prefix+'privacy/#pageriff"]').length,1,path);
      if(tool.status==='private-beta') assert.equal($('main .primary').attr('href'),'#steps',path);
    }
    if(tool.id==='demoframe') {
      if(tool.status==='private-beta') assert($('a.primary[href$="#demo"]').length,path);
      for(const format of ['landscape','portrait']) {
        const file=base+'media/demoframe-'+format;
        assert.equal($('#demo video[controls][poster="'+file+'.webp"] source[src="'+file+'.mp4"]').length,1,path);
      }
    }
  }
  assert(!/github\.com\/wankun10086\/ai-tools-global\b/i.test(output),path+' links to the website source');
  assert(!output.includes('undefined/'),path);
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
