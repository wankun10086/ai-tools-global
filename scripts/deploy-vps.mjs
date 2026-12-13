// Called by Build.ps1 after a verified main pair. Never publish the working tree's dist/.
import assert from 'node:assert/strict';
import { execFile, execFileSync, spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import { once } from 'node:events';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync } from 'node:fs';
import { homedir, tmpdir } from 'node:os';
import { join } from 'node:path';
import { createInterface } from 'node:readline';
import { promisify } from 'node:util';

const repository = 'https://github.com/wankun10086/ai-tools-global.git';
const origin = 'https://reedbench.20264096.xyz/';
const profile = join(homedir(), '.ssh', 'reedbench-vps.conf');
const git = (...args) => execFileSync('git', args, { encoding: 'utf8', timeout: 30000 }).trim();

export function checkPair(sha) {
  assert.match(sha, /^[a-f0-9]{40}$/);
  assert.equal(git('remote', 'get-url', 'origin'), repository);
  assert.equal(git('symbolic-ref', '--short', 'HEAD'), 'main');
  assert.equal(git('rev-parse', 'HEAD'), sha, 'Local main changed');
  assert.match(git('log', '-1', '--format=%B', sha), /^Build-Checkpoint: main 2\/2$/m);
  assert.equal(git('ls-remote', '--exit-code', '--refs', 'origin', 'refs/heads/main'),
    sha + '\trefs/heads/main', 'GitHub main changed');
}

export function prepare(sha, dir) {
  const source = join(dir, 'source');
  const archive = join(dir, 'source.tar');
  const bundle = join(dir, 'site.tar');
  mkdirSync(source);
  git('-c', 'core.autocrlf=false', 'archive', '--format=tar', '-o', archive, sha);
  execFileSync('tar', ['-xf', archive, '-C', source]);
  const env = { ...process.env, SITE_URL: origin, INDEX_SITE: 'true' };
  delete env.CF_PAGES;
  delete env.CF_PAGES_URL;
  delete env.CF_PAGES_BRANCH;
  const options = { cwd: source, env, stdio: 'inherit' };
  // Fixed commands only, including on Windows where npm is a command shim.
  execFileSync('pwsh', ['-NoProfile', '-NonInteractive', '-Command',
    'npm ci --ignore-scripts --prefer-offline --no-audit --no-fund && npm run build; exit $LASTEXITCODE'], options);
  const dist = join(source, 'dist');
  assert(readFileSync(join(dist, 'robots.txt'), 'utf8').includes('Sitemap: ' + origin + 'sitemap-index.xml'));
  execFileSync('tar', ['-cf', bundle, '--exclude=_headers', '-C', dist, '.']);
  assert(statSync(bundle).size <= 128 * 1024 * 1024, 'Release exceeds the VPS size limit');
  return { source, bytes: readFileSync(bundle) };
}

// The remote holds its release lock until we confirm. EOF, timeout or a failed
// check leaves the previous site active, including when the client disappears.
export async function publish(ssh, sha, bytes, verify) {
  const lines = createInterface({ input: ssh.stdout, crlfDelay: Infinity })[Symbol.asyncIterator]();
  const closed = once(ssh, 'close').catch(error => error);
  ssh.stdin.on('error', () => {}); // A rejected upload also closes stdout and exits nonzero.
  try {
    ssh.stdin.write(bytes);
    assert.equal((await lines.next()).value, 'READY ' + sha, 'VPS did not accept release');
    await verify();
    ssh.stdin.end('CONFIRM ' + sha + '\n');
    assert.equal((await lines.next()).value, 'OK ' + sha, 'VPS did not confirm release');
  } finally {
    ssh.stdin.end();
    const result = await closed;
    if (result instanceof Error) throw result;
  }
  assert.equal(ssh.exitCode, 0, 'SSH did not exit successfully');
}

async function deploy(sha) {
  checkPair(sha);
  assert(existsSync(profile), 'Configure ~/.ssh/reedbench-vps.conf as described in deploy/vps/README.md');
  const dir = mkdtempSync(join(tmpdir(), 'reedbench-publish-'));
  try {
    const { source, bytes } = prepare(sha, dir);
    const digest = createHash('sha256').update(bytes).digest('hex');
    const ssh = spawn('ssh', ['-F', profile, '-T', '-o', 'BatchMode=yes', '-o', 'StrictHostKeyChecking=yes',
      '-o', 'ClearAllForwardings=yes', '-o', 'ForwardAgent=no', '-o', 'ConnectTimeout=15',
      '-o', 'ServerAliveInterval=15', '-o', 'ServerAliveCountMax=3', 'reedbench-vps',
      'publish', sha, digest, String(bytes.length)], { stdio: ['pipe', 'pipe', 'inherit'], timeout: 540000 });
    await publish(ssh, sha, bytes, async () => {
      const { stdout } = await promisify(execFile)(process.execPath, ['scripts/check-vps.mjs'],
        { cwd: source, timeout: 135000 });
      console.log(stdout.trim());
      checkPair(sha);
    });
    console.log('Deployed and verified ' + sha + ' at ' + origin);
  } finally {
    rmSync(dir, { recursive: true, force: true, maxRetries: 3 });
  }
}

if (import.meta.main) await deploy(process.argv[2]);
