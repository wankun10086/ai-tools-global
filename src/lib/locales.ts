// Language URLs are stable across production and the GitHub Pages preview.
export const locales = {
  en: { name: 'English', tag: 'en', date: 'en-GB' },
  fr: { name: 'Français', tag: 'fr', date: 'fr-FR' },
  de: { name: 'Deutsch', tag: 'de', date: 'de-DE' },
  zh: { name: '简体中文', tag: 'zh-Hans', date: 'zh-CN' },
  'zh-hant': { name: '繁體中文', tag: 'zh-Hant', date: 'zh-TW' }
} as const;
export type Lang = keyof typeof locales;
export const languages = Object.keys(locales) as Lang[];
export const langTag = (lang: Lang) => locales[lang].tag;
export const prefix = (lang: Lang) => lang === 'en' ? '' : lang + '/';
