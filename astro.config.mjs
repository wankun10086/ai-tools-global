import { defineConfig } from 'astro/config';
import sitemap from '@astrojs/sitemap';

const location = new URL(process.env.SITE_URL || process.env.CF_PAGES_URL || 'http://localhost:4321/');
const indexable = process.env.INDEX_SITE === 'true'
  && !!process.env.SITE_URL && location.protocol === 'https:'
  && !location.hostname.endsWith('.pages.dev')
  && (!process.env.CF_PAGES || process.env.CF_PAGES_BRANCH === 'main');

export default defineConfig({
  site: location.origin,
  base: location.pathname,
  trailingSlash: 'always',
  integrations: [sitemap()],
  devToolbar: { enabled: false },
  vite: {
    define: { 'import.meta.env.SITE_INDEXABLE': JSON.stringify(indexable) },
    server: { watch: { ignored: ['**/.assets-temp/**','**/.preview/**','**/apps/**'] } }
  }
});
