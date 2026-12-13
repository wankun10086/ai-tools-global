import { readFileSync, existsSync, readdirSync } from 'node:fs';
import { join, relative, sep } from 'node:path';
import assert from 'node:assert/strict';
import { load } from 'cheerio';
import { langTag, languages, locales, prefix as languagePrefix } from '../src/lib/locales.ts';
import { subtitleSample } from '../src/lib/subtitles.ts';
import { ui } from '../src/lib/ui.ts';
import { accountText } from '../src/lib/account-ui.ts';
import { accessText } from '../src/lib/access-ui.ts';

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
const paid = products.filter(t=>t.tier==='paid');
function verifyPaidListing(container,tool,lang,heading,path) {
  const entry=container.find('.paid-project[data-project="'+tool.id+'"]');
  assert.equal(entry.length,1,path);
  assert.equal(entry.find(heading).text().trim(),tool.name,path);
  assert.equal(entry.find('.summary').text().trim(),tool[lang].summary,path);
  // Check the entire public area, including any hidden or sibling content.
  const restricted = '.lead, .changes, .studies, #steps, #demo, .headline, .desc, ' +
    'figure, img, picture, video, source, iframe, [download], a[href*="github.com"]';
  assert.equal(container.find(restricted).length,0,path);
  for (const other of languages) {
    if(other!==lang) assert(!container.text().includes(tool[other].summary),path);
  }
}
for(const lang of languages) {
  const prefix = languagePrefix(lang);
  const home = load(readFileSync(join(dist,prefix,'index.html'),'utf8'));
  const updates = load(readFileSync(join(dist,prefix,'updates/index.html'),'utf8'));
  assert.equal(home('#tools .lead').length,products.length-paid.length);
  assert.equal(home('#tools .paid-project').length,paid.length);
  assert.equal(home('#tools h1').text(),ui[lang].tagline);
  for(const product of products) {
    const {id,name,status}=product;
    const path=prefix+'tools/'+id+'/';
    assert(paths.has(path+'index.html'),path);
    const link='a[href="'+base+path+'"]';
    if(products.length<6) {
      const label=home('.tool-index a[href="#'+id+'"] span').text().trim();
      assert.equal(label,accessText[lang][product.tier],path);
    }
    if(product.tier==='paid') {
      verifyPaidListing(home('#tools #'+id),product,lang,'h2 '+link,path);
      for(const $ of [home,updates]) {
        assert.equal($('.changes '+link).length,0,path);
        assert(!$('.changes').text().includes(name),path);
      }
      continue;
    }
    const entry=home('#tools #'+id+' .lead');
    assert.equal(entry.find('.tier-free').text().trim(),accessText[lang].free,path);
    assert.equal(entry.find('h2 '+link).text(),name,path);
    assert.equal(entry.find('.headline').text(),product[lang].headline,path);
    assert(updates('.changes').text().includes(product.changes[0][lang]),path);
    assert(entry.find('figure').length && entry.find('.primary').length,path);
    if(status==='private-beta') {
      assert.equal(entry.find('.download, .guide, .launch, [download], a[href*="github.com"]').length,0,path);
      assert.equal(entry.find('.primary').attr('href'),base+path,path);
    }
    if(id==='demoframe') {
      assert.equal(entry.find('video[controls] source').length,2,path);
      assert.equal(entry.find('button[aria-pressed=true]').length,1,path);
    }
    if(id==='terncue') {
      assert.equal(entry.find('button[data-mode]').length,2,path);
      assert(entry.find('a[href="'+base+path+'#how-it-works"]').length,path);
      const detail=load(readFileSync(join(dist,path,'index.html'),'utf8'));
      const sample=subtitleSample(lang);
      const guide=load(readFileSync(join(dist,prefix,'guides/translate-srt/index.html'),'utf8'));
      assert.equal(guide('pre').text(),[sample.number,sample.timing,sample.source,sample.translation].join('\n'),path);
      assert.equal(guide('a[download]').last().attr('href'),base+sample.file,path);
      assert.equal(entry.find('#translation').text(),sample.translation,path);
      assert.equal(detail('#how-it-works .translation').text(),sample.translation,path);
      const tracks = detail('#demo track[kind=captions]');
      assert.equal(tracks.length,languages.length,path);
      assert.equal(tracks.filter('[default]').length,1,path);
      assert.equal(tracks.filter('[default]').attr('srclang'),langTag(lang),path);
      for(const l of languages) {
        const track=tracks.filter('[srclang="'+langTag(l)+'"]');
        assert.equal(track.attr('label'),locales[l].name,path);
        assert.equal(track.attr('src'),base+'media/TernCue-demo.'+langTag(l)+'.vtt',path);
      }
      assert.equal(detail('#how-it-works input[type=radio]').length,3,path);
    }
    assert(updates('.changes '+link).length,'Missing from updates: '+path);
  }
}
assert.equal(html.length,languages.length*(6+products.length),'Unexpected number of translated pages');
assert(paths.has('sitemap-index.xml') && paths.has('robots.txt'));
for (const path of outputs) {
  assert(!/(^|\/)(\.env|\.git|docs\/|src\/|node_modules\/)|\.(?:map|cs|md|ts|json|csv|ps1|(?:db|sqlite3?)(?:-(?:wal|shm|journal))?)$/i.test(path), 'Unexpected artifact: '+path);
  assert(!/(^|\/)pageriff[-_.].*\.(?:webp|avif|png|jpe?g|svg|mp4|webm)$/i.test(path),'Paid media in static build: '+path);
  if(!/\.(?:html|css|js)$/.test(path)) continue;
  const output = readFileSync(join(dist,path),'utf8');
  assert(!/pageriff-study|media\/pageriff-|\?study=(?:cinema|swiss|code|editorial|demo)\b/i.test(output),
    'Paid study published in '+path);
  if(!path.endsWith('.html')) continue;
  const $ = load(output);
  const current = new URL(base+path.replace(/index\.html$/,''), location.origin);
  assert.equal($('link[rel=canonical]').attr('href'),current.href,path);
  assert.equal($('h1').length,1,path);
  const lang=languages.find(l => l!=='en' && path.startsWith(languagePrefix(l))) ?? 'en';
  const prefix=languagePrefix(lang);
  const page=path.slice(prefix.length).replace(/index\.html$/,'');
  assert.equal($('html').attr('lang'),langTag(lang),path);
  assert.equal($('a[data-paid-project]').length,paid.length,path);
  for(const tool of paid) {
    const anchor=$('a[data-paid-project="'+tool.id+'"]');
    assert.equal(anchor.closest('[hidden]').length,1,path);
    assert.equal(anchor.attr('href'),base+prefix+'tools/'+tool.id+'/',path);
    assert.equal(anchor.text().trim(),tool.name,path);
  }
  if(page==='privacy/') {
    for(const id of ['accounts','demoframe','pageriff']) assert.equal($('main #'+id).length,1,path);
  }
  const accountEnabled=location.href==='https://reedbench.20264096.xyz/';
  const dialog=$('dialog#account');
  assert.equal(dialog.length,accountEnabled?1:0,path);
  assert.equal($('.account-trigger').length,dialog.length,path);
  if (accountEnabled) {
    assert.equal($('.account-trigger').attr('aria-label'),accountText[lang].login,path);
    assert.equal(dialog.find('form').attr('method'),'dialog',path);
    assert.equal(dialog.find('input[type=password]').length,3,path);
    assert.equal(dialog.find('input[type=password][value]').length,0,path);
    assert.equal(dialog.find('.management[hidden]').length,1,path);
    assert.equal(dialog.find('button.account-switch[type=button]').text().trim(),accountText[lang].register,path);
    assert.equal(dialog.find('.project-list').children().length,0,path);
    assert.equal(dialog.find('.access a').attr('href'),base+prefix+'privacy/#accounts',path);
  }
  assert.equal($('link[hreflang]').length,languages.length+1,path);
  assert.equal($('link[hreflang="x-default"]').attr('href'),location.origin+base+page,path);
  assert.equal($('[data-switch]').length,languages.length,path);
  assert.equal($('[data-switch][aria-current]').length,1,path);
  assert.equal($('[data-switch][aria-current]').attr('lang'),langTag(lang),path);
  for(const l of languages) {
    const tag=langTag(l);
    const href=base+languagePrefix(l)+page;
    const option=$('a[data-switch][hreflang="'+tag+'"]');
    assert.equal(option.text(),locales[l].name,path);
    assert.equal(option.attr('href'),href,path);
    assert.equal($('link[rel=alternate][hreflang="'+tag+'"]').attr('href'),location.origin+href,path);
  }
  if (process.env.INDEX_SITE !== 'true') assert.equal($('meta[name=robots]').attr('content'),'noindex',path);
  const tool = products.find(t=>page==='tools/'+t.id+'/');
  if(page.startsWith('tools/')) assert(tool,path);
  if(tool?.tier==='paid') {
    verifyPaidListing($('main'),tool,lang,'h1',path);
    const teaser=$('main .paid-project');
    assert.equal(teaser.attr('data-live'),String(accountEnabled),path);
    if (accountEnabled) {
      assert.equal(teaser.find('.access-box[hidden] .apply[hidden]').length,1,path);
      assert.equal(teaser.find('.checkout[href]').length,0,path);
      assert.equal(teaser.find('.apply .review').text(),accessText[lang].review,path);
      assert.equal(teaser.find('.authorized[hidden] .gallery:empty').length,1,path);
    } else {
      assert.equal(teaser.find('a.primary').attr('href'),'https://reedbench.20264096.xyz/'+prefix+page,path);
      assert.equal(teaser.find('form, .authorized, .checkout').length,0,path);
    }
    assert.equal($('script[type="application/ld+json"]').length,0,path);
    assert.equal($('meta[name=description]').attr('content'),tool[lang].summary,path);
    assert.equal($('meta[property="og:description"]').attr('content'),tool[lang].summary,path);
    assert.equal($('meta[property="og:image"]').attr('content'),location.origin+base+'media/train.webp',path);
  } else if(tool) {
    const schema = JSON.parse($('script[type="application/ld+json"]').text());
    assert.equal(schema.name,tool.name);
    assert.equal(schema.inLanguage,langTag(lang),path);
    assert.equal($('main .lead .tier-free').text().trim(),accessText[lang].free,path);
    assert.equal($('main .lead .headline').text(),tool[lang].headline,path);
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
