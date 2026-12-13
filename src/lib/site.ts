import { getCollection, type CollectionEntry } from 'astro:content';
import { productAccess } from './product';
import { locales, prefix, type Lang } from './locales';
import { ui } from './ui';
export type Tool = CollectionEntry<'tools'>;
export { languages, langTag, locales, prefix, type Lang } from './locales';
export const root = import.meta.env.BASE_URL.replace(/\/?$/, '/');
export const link = (lang: Lang, path = '') => root + prefix(lang) + path;
export const productPath = (tool: Tool) => 'tools/' + tool.id + '/';
export const betaLabel = (lang: Lang) => ui[lang].beta;
export const release = (tool: Tool, version = tool.data.version) =>
  tool.data.github && tool.data.github + '/releases/tag/' + version;
export function download({data}: Tool) {
  const access = productAccess(data);
  return access?.kind === 'download' ? access.href : undefined;
}
export const formatted = (day:string, lang:Lang) => new Date(day).toLocaleDateString(
  locales[lang].date, { day:'numeric', month:'short', year:'numeric', timeZone:'UTC' });
export async function catalog() {
  const tools = await getCollection('tools');
  for (const t of tools) {
    if (t.data.version !== t.data.changes[0].version) throw Error('Latest change must match ' + t.id + ' version');
  }
  return tools.sort((a,b) => b.data.published.localeCompare(a.data.published) || a.id.localeCompare(b.id));
}
