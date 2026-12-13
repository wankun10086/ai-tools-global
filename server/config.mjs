import { mkdirSync } from 'node:fs';
import { homedir } from 'node:os';
import { join } from 'node:path';

export function options() {
  if (process.env.RB_MODE === 'production') {
    return {
      database: '/accounts/reedbench.sqlite',
      origin: 'https://reedbench.20264096.xyz',
      secureCookies: true
    };
  }
  const directory = join(homedir(), '.reedbench-dev');
  mkdirSync(directory, {recursive:true,mode:0o700});
  return {
    database: join(directory,'reedbench.sqlite'),
    origin: 'http://127.0.0.1:4321',
    secureCookies: false
  };
}
