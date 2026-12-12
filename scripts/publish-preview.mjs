// Publish the static preview to the website's own Pages branch.
import { execFileSync } from 'node:child_process';
import { cpSync, mkdtempSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { tmpdir } from 'node:os';
import assert from 'node:assert/strict';
import { load } from 'cheerio';

const repo='wankun10086/ai-tools-global';
const [owner,project]=repo.split('/');
const url=`https://${owner}.github.io/${project}/`;
const published='https://github.com/'+repo+'.git';
const pages='refs/heads/gh-pages';
const git=(...args)=>execFileSync('git',args,{encoding:'utf8'}).trim();
const gh=(...args)=>execFileSync('gh',args,{encoding:'utf8'}).trim();
assert.equal(git('remote','get-url','origin'),published);
assert.equal(git('remote','get-url','--push','origin'),published);
assert.equal(git('rev-parse','HEAD'),git('ls-remote','origin','refs/heads/main').split(/\s/)[0],'Push the source first.');
assert.equal(gh('api','repos/'+repo,'--jq','.default_branch'),'main');
const files=readdirSync('dist',{recursive:true,withFileTypes:true}).filter(f=>f.isFile());
assert(files.some(f=>join(f.parentPath,f.name)===join('dist','index.html')),'Build the website first.');
for(const f of files) {
  const name=join(f.parentPath,f.name);
  assert(/\.(?:html|xml|png|webp|css|js|woff2?|svg|srt|vtt|mp4)$/.test(f.name) || ['_headers','robots.txt','licenses.txt'].includes(f.name),name);
  if (!name.endsWith('.html')) continue;
  const $=load(readFileSync(name,'utf8'));
  assert($('link[rel=canonical]').attr('href')?.startsWith(url),'Use SITE_URL='+url);
  assert.equal($('meta[name=robots]').attr('content'),'noindex');
}
const temp=mkdtempSync(join(tmpdir(),'reedbench-pages-'));
const run=(...args)=>git('-C',temp,...args);
run('init','-b','gh-pages');
run('config','core.autocrlf','false');
run('remote','add','origin',published);
if(run('ls-remote','origin',pages)) {
  run('fetch','--depth=1','origin',pages);
  run('reset','--mixed','FETCH_HEAD');
}
cpSync('dist',temp,{recursive:true,filter:p=>!p.endsWith('_headers')});
writeFileSync(join(temp,'.nojekyll'),'');
run('add','--all');
if(run('status','--porcelain')) {
  run('commit','-m','Update bilingual Reedbench tool previews');
  run('push','origin','gh-pages');
}
assert.equal(run('rev-parse','HEAD'),run('ls-remote','origin',pages).split(/\s/)[0]);
if (gh('api','repos/'+repo,'--jq','.has_pages')==='false') {
  execFileSync('gh',['api','--method','POST','repos/'+repo+'/pages','--input','-'],{
    input:JSON.stringify({source:{branch:'gh-pages',path:'/'}}),encoding:'utf8'
  });
}
console.log('Check deployment status at '+url);
