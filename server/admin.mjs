// Bootstrap from the server console only. No public route can create the administrator.
import { createAuth } from './auth.mjs';
import { options } from './config.mjs';
import { stdin, stdout } from 'node:process';
import { emitKeypressEvents } from 'node:readline';

async function prompt(label) {
  stdout.write(label);
  emitKeypressEvents(stdin);
  stdin.setRawMode(true);
  stdin.resume();
  try {
    return await new Promise((resolve,reject)=>{
      let value = '';
      function onKey(text, key) {
        if (key.ctrl && key.name === 'c') reject(new Error('Cancelled'));
        else if (key.name === 'return' || key.name === 'enter') resolve(value);
        else if (key.name === 'backspace') { value=Array.from(value).slice(0,-1).join(''); return; }
        else { if (text && !key.ctrl && !key.meta && text >= ' ') value+=text; return; }
        stdin.off('keypress',onKey);
      }
      stdin.on('keypress',onKey);
    });
  } finally {
    stdin.setRawMode(false);
    stdin.pause();
    stdout.write('\n');
  }
}

async function readPassword() {
  if (stdin.isTTY) {
    const first = await prompt('New administrator password (15-128 characters): ');
    if (await prompt('Repeat password: ') !== first) throw new Error('Mismatch');
    return first;
  }
  // For a trusted operator piping over SSH. Never put the password in argv or an environment file.
  let line = '';
  for await (const chunk of stdin) {
    line+=chunk;
    if (line.length>1024) throw new Error('Invalid input');
  }
  return new TextDecoder('utf-8',{fatal:true}).decode(Buffer.from(line.trim(),'base64'));
}

process.umask(0o077);
const app = createAuth(options());
try {
  const secret = await readPassword();
  await app.createAdmin(process.argv[2] || 'admin',secret);
  console.log('Reedbench administrator created.');
} catch (error) {
  console.error(error.status === 409 ? 'Administrator already configured.' : 'Administrator creation failed. Check input and database.');
  process.exitCode=1;
} finally {
  app.close();
}
