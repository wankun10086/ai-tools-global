import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { productSchema, productAccess, productMetadata } from '../src/lib/product.ts';

const sample = JSON.parse(readFileSync('src/content/tools/terncue.json','utf8'));
const { asset, github, ...base } = sample;
const webUrl = 'https://app.example.org/';

test('Product details and each release note require all five translations',()=>{
  assert(productSchema.safeParse(sample).success);
  for(const lang of ['en','zh','fr','de','zh-hant']) {
    const missing=structuredClone(sample);
    delete missing[lang];
    assert.equal(productSchema.safeParse(missing).success,false,lang);
    const incomplete={...sample,[lang]:{...sample[lang],headline:'   '}};
    assert.equal(productSchema.safeParse(incomplete).success,false,lang);
    const changes=structuredClone(sample.changes);
    changes.push({...changes[0],version:'v0.0.1',[lang]:'  '});
    assert.equal(productSchema.safeParse({...sample,changes}).success,false,lang);
    delete changes.at(-1)[lang];
    assert.equal(productSchema.safeParse({...sample,changes}).success,false,lang);
  }
});

test('Templates link to a release and use document metadata',()=>{
  const doc = productSchema.parse({...base, github, type:'template', asset:'check.xlsx'});
  const file = github+'/releases/download/'+doc.version+'/check.xlsx';
  assert.deepEqual(productAccess(doc), {kind:'download', href:file});
  assert.deepEqual(productMetadata(doc), {'@type':'DigitalDocument', version:doc.version, contentUrl:file});
});

test('Public web apps retain installation instructions and only accept public HTTPS links',()=>{
  const data = {...base, github, type:'web', webUrl};
  const app = productSchema.parse(data);
  assert.deepEqual(productAccess(app), {kind:'launch', href:webUrl, guide:github+'#installation'});
  assert.equal(productMetadata(app)['@type'],'WebApplication');
  assert.equal(productMetadata(app).sameAs,webUrl);
  for(const webUrl of ['http://example.org','https://localhost','https://u:p@example.org','https://example.org/?key=example']) {
    assert.equal(productSchema.safeParse({...data,webUrl}).success,false);
  }
  assert.equal(productSchema.safeParse({...data,asset}).success,false);
  assert.equal(productSchema.safeParse({...data,type:'template'}).success,false);
});

for(const type of ['web','template']) {
  test(type+' requires a public repo, falls back to a guide and keeps private links out',()=>{
    const data = {...base,type};
    assert.equal(productSchema.safeParse(data).success,false);
    const pub = productSchema.parse({...data,github});
    assert.deepEqual(productAccess(pub),{kind:'guide',href:github+'#installation'});
    assert.equal(productMetadata(pub).usageInfo,github+'#installation');
    const beta = productSchema.parse({...data,status:'private-beta'});
    assert.equal(productAccess(beta),undefined);
    for(const field of [{github},{asset},{webUrl},{checkoutUrl:webUrl}]) {
      assert.equal(productSchema.safeParse({...beta,...field}).success,false);
    }
    assert.equal(productSchema.safeParse({...pub,checkoutUrl:webUrl}).success,false);
    assert(!['offers','sameAs','contentUrl','usageInfo','downloadUrl'].some(k=>k in productMetadata(beta)));
  });
}
