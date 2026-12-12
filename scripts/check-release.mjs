import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
const tool=JSON.parse(readFileSync('src/content/tools/terncue.json','utf8'));
const url=tool.github+'/releases/download/'+tool.version+'/'+tool.asset;
async function fetchChecked(link) {
  const res=await fetch(link, {signal:AbortSignal.timeout(180_000)});
  assert(res.ok, link+' returned '+res.status);
  return res;
}
const checksum=(await (await fetchChecked(url+'.sha256')).text()).trim().split(/\s/)[0].toLowerCase();
assert.match(checksum,/^[a-f0-9]{64}$/);
const sha=createHash('sha256');
let length=0;
for await(const chunk of (await fetchChecked(url)).body) { sha.update(chunk); length+=chunk.length; }
assert.equal(sha.digest('hex'),checksum);
assert(length>1_000_000);
console.log('Anonymous download verified',tool.version,length,checksum);
