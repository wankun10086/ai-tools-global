import { createAuth } from './auth.mjs';
import { options } from './config.mjs';

if (process.env.RB_MODE !== 'production') throw new Error('Use Astro for local accounts.');
process.umask(0o077);
const app = createAuth(options());
app.server.listen(8080,'0.0.0.0');
function stop() {
  app.server.close(()=>app.close());
}
process.once('SIGTERM',stop);
process.once('SIGINT',stop);
