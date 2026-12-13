import { createHash, randomBytes, scrypt, timingSafeEqual } from 'node:crypto';
import { createServer } from 'node:http';
import { DatabaseSync } from 'node:sqlite';
import { promisify } from 'node:util';

const derive = promisify(scrypt);
const lifetime = 12 * 60 * 60;
const digest = value => createHash('sha256').update(value).digest('hex');
const random = () => randomBytes(32).toString('base64url');
const algorithms = { N: 2 ** 16, r: 8, p: 2, maxmem: 80 * 1024 * 1024 };

class RequestError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

function requireValue(ok, status = 400, message = 'invalid_request') {
  if (!ok) throw new RequestError(status, message);
}

function username(value) {
  requireValue(typeof value === 'string' && /^[a-zA-Z0-9][a-zA-Z0-9._-]{2,31}$/.test(value), 400, 'invalid_username');
  return value.toLowerCase();
}

function password(value) {
  const size = typeof value === 'string' ? Array.from(value).length : 0;
  requireValue(size >= 15 && size <= 128 && value.trim().length && value.isWellFormed(), 400, 'invalid_password');
  return value;
}

async function encode(secret, salt = random()) {
  const key = await derive(password(secret), salt, 32, algorithms);
  return ['scrypt-v1', salt, key.toString('base64url')].join('$');
}

// A missing account still incurs the same amount of password hashing work.
const dummy = ['scrypt-v1', random(), random()].join('$');
async function matches(secret, record = dummy) {
  const [, salt] = record.split('$');
  return timingSafeEqual(Buffer.from(await encode(secret, salt)), Buffer.from(record));
}

async function readBody(req, fields) {
  requireValue(/^application\/json(?:\s*;\s*charset=utf-8)?$/i.test(req.headers['content-type'] || ''), 415);
  let length = 0;
  const chunks = [];
  for await (const part of req) {
    length += part.length;
    requireValue(length <= 4096, 413);
    chunks.push(part);
  }
  let body;
  try {
    body = JSON.parse(new TextDecoder('utf-8', {fatal:true}).decode(Buffer.concat(chunks)));
  } catch {
    throw new RequestError(400, 'invalid_request');
  }
  requireValue(body && typeof body === 'object' && !Array.isArray(body) &&
    Object.keys(body).length === fields.length && fields.every(key => Object.hasOwn(body, key)));
  return body;
}

function profile(row) {
  return row ? {username:row.username, role:row.role, mustChangePassword:!!row.change_required} : null;
}

export function createAuth({database, origin, secureCookies = true}) {
  const url = new URL(origin);
  if (url.origin !== origin || (secureCookies ? url.protocol !== 'https:' : !['127.0.0.1','localhost'].includes(url.hostname))) {
    throw new Error('Invalid account service origin');
  }
  const name = secureCookies ? '__Host-rb_session' : 'rb_dev_session';
  const db = new DatabaseSync(database);
  db.exec(`
    PRAGMA foreign_keys=ON;
    PRAGMA busy_timeout=3000;
    PRAGMA journal_mode=WAL;
    CREATE TABLE IF NOT EXISTS accounts (
      username TEXT PRIMARY KEY,
      role TEXT NOT NULL CHECK(role IN ('admin','user')),
      secret TEXT NOT NULL,
      enabled INTEGER NOT NULL DEFAULT 1,
      change_required INTEGER NOT NULL
    );
    CREATE TABLE IF NOT EXISTS sessions (
      digest TEXT PRIMARY KEY,
      username TEXT NOT NULL REFERENCES accounts(username) ON DELETE CASCADE,
      expires INTEGER NOT NULL
    );
    CREATE INDEX IF NOT EXISTS sessions_account ON sessions(username);
    CREATE INDEX IF NOT EXISTS sessions_expiry ON sessions(expires);
  `);
  const lookup = db.prepare('SELECT * FROM accounts WHERE username=?');
  const active = db.prepare(`
    SELECT a.* FROM sessions s JOIN accounts a ON s.username=a.username
    WHERE s.digest=? AND s.expires>? AND a.enabled=1
  `);
  const expire = db.prepare('DELETE FROM sessions WHERE expires<=?');
  const revoke = db.prepare('DELETE FROM sessions WHERE username=?');
  const end = db.prepare('DELETE FROM sessions WHERE digest=?');
  const insert = db.prepare('INSERT INTO accounts(username,role,secret,change_required) VALUES(?,?,?,?)');
  const issue = db.prepare('INSERT INTO sessions(digest,username,expires) VALUES(?,?,?)');
  const list = db.prepare("SELECT username,enabled,change_required FROM accounts WHERE role='user' ORDER BY username");
  const setPassword = db.prepare('UPDATE accounts SET secret=?,change_required=0 WHERE username=?');
  const setEnabled = db.prepare("UPDATE accounts SET enabled=? WHERE username=? AND role='user'");

  function transaction(work) {
    db.exec('BEGIN IMMEDIATE');
    try {
      const result = work();
      db.exec('COMMIT');
      return result;
    } catch (error) {
      db.exec('ROLLBACK');
      throw error;
    }
  }

  function session(req) {
    const pair = (req.headers.cookie || '').split(';').map(v=>v.trim()).find(v=>v.startsWith(name+'='));
    return digest(pair?.slice(name.length+1) || '');
  }
  function signedIn(id) {
    const row = active.get(id, Date.now());
    requireValue(row, 401, 'unauthorized');
    return row;
  }
  function admin(id) {
    const row = signedIn(id);
    requireValue(row.role === 'admin' && !row.change_required, 403, 'forbidden');
  }
  function setCookie(res, token) {
    const flags = '; Path=/; HttpOnly; SameSite=Strict; Max-Age=' + (token ? lifetime : 0);
    res.setHeader('Set-Cookie', name+'='+token+flags+(secureCookies ? '; Secure' : ''));
  }
  function signIn(id, user, res) {
    const token = random();
    end.run(id);
    expire.run(Date.now());
    issue.run(digest(token), user.username, Date.now()+lifetime*1000);
    setCookie(res, token);
    return { user: profile(user) };
  }

  // Bound both memory use and login attempts, independently of proxy-supplied IP headers.
  const attempts = new Map();
  let nextReset = 0, total = 0, busy = 0;
  async function limited(key, work) {
    if (Date.now() >= nextReset) {
      attempts.clear();
      total = 0;
      nextReset = Date.now()+60000;
    }
    const count = attempts.get(key) || 0;
    requireValue(count < 10 && total < 120 && busy < 2, 429, 'rate_limited');
    attempts.set(key, count+1);
    total++;
    busy++;
    try { return await work(); }
    finally { busy--; }
  }

  // Administrator creation is only available to the operator CLI, outside the HTTP routes.
  async function createAdmin(input, secret) {
    const user = username(input);
    const encoded = await encode(secret);
    transaction(()=>{
      requireValue(!db.prepare("SELECT 1 FROM accounts WHERE role='admin'").get() && !lookup.get(user),
        409, 'username_taken');
      insert.run(user, 'admin', encoded, 0);
    });
  }

  async function handle(req, res) {
    const id = session(req);
    const route = req.method+' '+req.url.replace(/\/$/, '');
    if (req.method === 'POST') requireValue(req.headers.origin === origin, 403, 'forbidden');
    switch (route) {
      case 'GET /api/auth/session':
        return { user: profile(active.get(id, Date.now())) };
      case 'POST /api/auth/login': {
        const data = await readBody(req, ['username','password']);
        const user = username(data.username);
        return limited(user, async ()=>{
          const before = lookup.get(user);
          const verified = await matches(data.password, before?.secret);
          return transaction(()=>{
            const current = lookup.get(user);
            requireValue(verified && current?.enabled && current.secret === before?.secret, 401, 'invalid_credentials');
            return signIn(id, current, res);
          });
        });
      }
      case 'POST /api/auth/logout':
        await readBody(req, []);
        end.run(id);
        setCookie(res, '');
        return {ok:true};
      case 'POST /api/auth/password': {
        const {currentPassword, newPassword} = await readBody(req,['currentPassword','newPassword']);
        const user = signedIn(id);
        requireValue(password(newPassword) !== currentPassword, 400, 'password_unchanged');
        return limited(user.username, async ()=>{
          requireValue(await matches(currentPassword, user.secret), 401, 'invalid_credentials');
          const encoded = await encode(newPassword);
          return transaction(()=>{
            const current = signedIn(id);
            requireValue(current.secret === user.secret, 401, 'unauthorized');
            setPassword.run(encoded, user.username);
            revoke.run(user.username);
            return signIn(id, lookup.get(user.username), res);
          });
        });
      }
      case 'GET /api/auth/users':
        admin(id);
        return {users:list.all().map(row=>({
          username:row.username, enabled:!!row.enabled, mustChangePassword:!!row.change_required
        }))};
      case 'POST /api/auth/users': {
        admin(id);
        const data = await readBody(req, ['username','password']);
        const user = username(data.username);
        return limited('create:'+user, async ()=>{
          const encoded = await encode(data.password);
          return transaction(()=>{
            admin(id);
            requireValue(!lookup.get(user), 409, 'username_taken');
            insert.run(user, 'user', encoded, 1);
            return {ok:true};
          });
        });
      }
      case 'POST /api/auth/status': {
        admin(id);
        const data = await readBody(req, ['username','enabled']);
        const user = username(data.username);
        requireValue(typeof data.enabled === 'boolean');
        return transaction(()=>{
          admin(id);
          requireValue(setEnabled.run(Number(data.enabled),user).changes === 1);
          if (!data.enabled) revoke.run(user);
          return {ok:true};
        });
      }
      default: throw new RequestError(404,'invalid_request');
    }
  }

  const server = createServer({requestTimeout:15000, headersTimeout:10000}, async (req,res)=>{
    res.setHeader('Cache-Control','private, no-store, no-transform');
    res.setHeader('Content-Type','application/json; charset=utf-8');
    res.setHeader('X-Content-Type-Options','nosniff');
    try {
      res.end(JSON.stringify(await handle(req,res)));
    } catch (error) {
      res.removeHeader('Set-Cookie');
      const known = error instanceof RequestError;
      res.statusCode = known ? error.status : 503;
      if (res.statusCode === 429) res.setHeader('Retry-After', '60');
      if (!known) console.error('Account service request failed');
      res.end(JSON.stringify({error:known ? error.message : 'unavailable'}));
    }
  });
  expire.run(Date.now());
  const cleanup = setInterval(()=>{
    // Expired tokens are already rejected by the session lookup.
    try { expire.run(Date.now()); }
    catch { console.error('Expired session cleanup deferred'); }
  }, 60*60*1000);
  cleanup.unref();
  return {server,createAdmin,close(){ clearInterval(cleanup); db.close(); }};
}
