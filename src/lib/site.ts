import { getCollection, type CollectionEntry } from 'astro:content';
import { productAccess } from './product';
export type Tool = CollectionEntry<'tools'>;
export type Lang = 'en' | 'zh';
export const languages: Lang[] = ['en', 'zh'];
export const langTag = (lang: Lang) => lang === 'zh' ? 'zh-Hans' : 'en';
export const root = import.meta.env.BASE_URL.replace(/\/?$/, '/');
export const tagline = {
  en:'Small tools for the repetitive work nobody enjoys.',
  zh:'解决那些不得不做、却总在重复的工作。'
};
export const link = (lang: Lang, path = '') => root + (lang === 'zh' ? 'zh/' : '') + path;
export const productPath = (tool: Tool) => 'tools/' + tool.id + '/';
export const betaLabel = (lang: Lang) => lang === 'zh' ? '邀请内测' : 'Private beta';
export const release = (tool: Tool, version = tool.data.version) =>
  tool.data.github && tool.data.github + '/releases/tag/' + version;
export function download({data}: Tool) {
  const access = productAccess(data);
  return access?.kind === 'download' ? access.href : undefined;
}
export const formatted = (day:string, lang:Lang) => new Date(day).toLocaleDateString(
  lang === 'zh' ? 'zh-CN' : 'en-GB', { day:'numeric', month:'short', year:'numeric', timeZone:'UTC' });
export async function catalog() {
  const tools = await getCollection('tools');
  for (const t of tools) {
    if (t.data.version !== t.data.changes[0].version) throw Error('Latest change must match ' + t.id + ' version');
  }
  return tools.sort((a,b) => b.data.published.localeCompare(a.data.published) || a.id.localeCompare(b.id));
}
