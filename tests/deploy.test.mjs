import { test } from 'node:test';
import assert from 'node:assert/strict';
import { EventEmitter } from 'node:events';
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { PassThrough } from 'node:stream';
import { publish } from '../scripts/deploy-vps.mjs';

const sha = 'a'.repeat(40);
const packet = Buffer.from([0, 128, 255, 13, 10]);

test('Public subtitles and notices use the same line endings as the release archive', () => {
  for (const entry of readdirSync('public', { recursive: true, withFileTypes: true })) {
    if (!entry.isFile() || !/\.(vtt|srt|txt)$/.test(entry.name)) continue;
    const file = join(entry.parentPath, entry.name);
    assert(!readFileSync(file).includes(13), 'Expected LF in ' + file);
  }
});

// All data stays in memory. Simulate the receiver holding the previous release
// until a single commit-specific confirmation arrives.
function receiver({ ready = sha, ack = sha, exit = 0 } = {}) {
  const ssh = Object.assign(new EventEmitter(), {
    stdin: new PassThrough(), stdout: new PassThrough(), received: []
  });
  ssh.stdin.on('data', chunk => {
    ssh.received.push(chunk);
    if (ssh.received.length === 1) ssh.stdout.write('READY ' + ready + '\n');
  });
  ssh.stdin.on('end', () => {
    if (ssh.received.length > 1) ssh.stdout.write('OK ' + ack + '\n');
    ssh.stdout.end();
    ssh.exitCode = exit;
    ssh.emit('close', exit);
  });
  return ssh;
}

test('Only confirm the precise release after public verification succeeds', async () => {
  const ssh = receiver();
  await publish(ssh, sha, packet, async () => {
    assert.deepEqual(ssh.received, [packet]);
  });
  assert.deepEqual(ssh.received, [packet, Buffer.from('CONFIRM ' + sha + '\n')]);
});

test('A failed health check or an unexpected release ends the session without confirmation', async () => {
  const ssh = receiver();
  await assert.rejects(publish(ssh, sha, packet, async () => { throw Error('offline'); }), /offline/);
  assert.deepEqual(ssh.received, [packet]);
  const stale = receiver({ ready: 'b'.repeat(40) });
  await assert.rejects(publish(stale, sha, packet, assert.fail), /did not accept/);
  assert.deepEqual(stale.received, [packet]);
});

test('Incorrect acknowledgement or SSH error cannot be reported as success', async () => {
  await assert.rejects(publish(receiver({ ack: 'wrong' }), sha, packet, async () => {}), /did not confirm/);
  await assert.rejects(publish(receiver({ exit: 1 }), sha, packet, async () => {}), /exit successfully/);
});
