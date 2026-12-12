import type { APIRoute } from 'astro';
import { root } from '../lib/site';
export const GET: APIRoute = ({site}) => new Response('User-agent: *\nAllow: /\n'
  + (import.meta.env.SITE_INDEXABLE ? 'Sitemap: ' + new URL(root+'sitemap-index.xml', site).href + '\n' : ''),
  { headers: { 'Content-Type':'text/plain; charset=utf-8' } });
