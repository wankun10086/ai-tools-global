import { closeSync, constants, fstatSync, lstatSync, openSync, readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';

const languages = ['en', 'fr', 'de', 'zh', 'zh-hant'];
const slug = /^[a-z0-9]+(?:-[a-z0-9]+)*$/;
const webp = /^[A-Za-z0-9_][A-Za-z0-9_-]{0,99}\.webp$/;
const text = value => typeof value === 'string' && value.trim().length > 0;
const lines = value => Array.isArray(value) && value.length > 0 && value.every(text);

function check(valid) {
  if (!valid) throw new Error('Invalid private project library');
}

function fields(value, names) {
  return value && typeof value === 'object' && !Array.isArray(value) &&
    Object.keys(value).length === names.length && names.every(key => Object.hasOwn(value, key));
}

function validate(page) {
  check(fields(page, ['headline','description','steps','notes','guide','studies']) &&
    text(page.headline) && text(page.description) && lines(page.steps) && lines(page.notes) &&
    lines(page.guide) && page.guide.length === 5 && Array.isArray(page.studies) && page.studies.length > 0);
  const ids = new Set();
  for (const item of page.studies) {
    check(fields(item, ['id','label','alt','lesson','file']) &&
      text(item.id) && slug.test(item.id) && !ids.has(item.id) &&
      text(item.label) && text(item.alt) && text(item.lesson) && text(item.file) && webp.test(item.file));
    ids.add(item.id);
  }
}

// Load a bounded snapshot from the operator's read-only volume. An HTTP
// request can only select a prevalidated response, never a filesystem path.
export function loadLibrary(directory) {
  const projects = new Map();
  let remaining = 32 * 1024 * 1024;
  function read(path, limit) {
    check(lstatSync(path, {throwIfNoEntry:false})?.isFile());
    const fd = openSync(path, constants.O_RDONLY | (constants.O_NOFOLLOW ?? 0));
    try {
      const stat = fstatSync(fd);
      check(stat.isFile() && stat.nlink === 1 && stat.size > 0 && stat.size <= Math.min(limit, remaining));
      const bytes = readFileSync(fd);
      check(bytes.length === stat.size);
      remaining -= bytes.length;
      return bytes;
    } finally {
      closeSync(fd);
    }
  }

  const root = lstatSync(directory, {throwIfNoEntry:false});
  if (root) check(root.isDirectory());
  for (const entry of root ? readdirSync(directory, {withFileTypes:true}) : []) {
    check(!entry.isSymbolicLink());
    if (!entry.isDirectory()) continue;
    const project = entry.name;
    check(slug.test(project));
    const folder = join(directory, project);
    const manifest = read(join(folder, 'content.json'), 512 * 1024);
    let pages;
    try {
      pages = JSON.parse(new TextDecoder('utf-8', {fatal:true}).decode(manifest));
    } catch {
      // Never print private excerpts from JSON parsing errors.
      throw new Error('Invalid private project manifest');
    }
    check(fields(pages, languages));
    const responses = new Map();
    for (const language of languages) {
      const page = pages[language];
      validate(page);
      responses.set(`/api/auth/content/${project}/${language}`, {
        type: 'application/json; charset=utf-8', bytes: Buffer.from(JSON.stringify(page))
      });
      for (const {file} of page.studies) {
        const path = `/api/auth/media/${project}/${file}`;
        if (responses.has(path)) continue;
        const bytes = read(join(folder, file), 8 * 1024 * 1024);
        check(bytes.length >= 20 && bytes.toString('latin1', 0, 4) === 'RIFF' &&
          bytes.readUInt32LE(4) === bytes.length - 8 && bytes.toString('latin1', 8, 12) === 'WEBP' &&
          ['VP8 ', 'VP8L', 'VP8X'].includes(bytes.toString('latin1', 12, 16)));
        responses.set(path, {type:'image/webp', bytes});
      }
    }
    projects.set(project, responses);
  }

  // auth.mjs verifies the session and project grant before each dispatch.
  function serveContent(req, res, project) {
    const item = projects.get(project)?.get(req.url.replace(/\/$/, ''));
    if (req.method !== 'GET' || !item) {
      res.statusCode = 404;
      res.setHeader('Content-Type','application/json; charset=utf-8');
      res.end(JSON.stringify({error:'invalid_request'}));
      return;
    }
    res.setHeader('Content-Type', item.type);
    res.setHeader('Content-Length', item.bytes.length);
    res.end(item.bytes);
  }
  return {paidProjects:[...projects.keys()].sort(), serveContent};
}
