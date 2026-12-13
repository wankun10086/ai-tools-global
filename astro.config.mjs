import { defineConfig } from 'astro/config';
import sitemap from '@astrojs/sitemap';
import { createAuth } from './server/auth.mjs';
import { options } from './server/config.mjs';

const location = new URL(process.env.SITE_URL || process.env.CF_PAGES_URL || 'http://localhost:4321/');
const indexable = process.env.INDEX_SITE === 'true'
  && !!process.env.SITE_URL && location.protocol === 'https:'
  && !location.hostname.endsWith('.pages.dev')
  && (!process.env.CF_PAGES || process.env.CF_PAGES_BRANCH === 'main');

// Local sessions use a separate database and are only available on the loopback dev server.
const accounts = {
  name: 'reedbench-local-accounts',
  hooks: {
    'astro:server:setup': async ({server}) => {
      if (process.env.RB_MODE === 'production') throw new Error('Use a separate account service in production.');
      let app;
      server.middlewares.use((req,res,next)=>{
        if (!req.url?.startsWith('/api/auth/')) return next();
        if (req.headers.host !== '127.0.0.1:'+req.socket.localPort || !['127.0.0.1','::ffff:127.0.0.1'].includes(req.socket.remoteAddress)) {
          res.writeHead(403).end();
          return;
        }
        app ??= createAuth({...options(),origin:'http://'+req.headers.host});
        // Astro enforces trailing slashes before integration middleware runs.
        req.url = req.url.replace(/\/$/, '');
        app.server.emit('request',req,res);
      });
      server.httpServer?.once('close',()=>app?.close());
    }
  }
};

export default defineConfig({
  site: location.origin,
  base: location.pathname,
  trailingSlash: 'always',
  server: {host:'127.0.0.1',port:4321},
  integrations: [sitemap(), accounts],
  devToolbar: { enabled: false },
  vite: {
    define: { 'import.meta.env.SITE_INDEXABLE': JSON.stringify(indexable) },
    server: { strictPort:true, watch: { ignored: ['**/.assets-temp/**','**/.preview/**','**/apps/**'] } }
  }
});
