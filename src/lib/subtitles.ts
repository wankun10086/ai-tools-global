import { readFileSync } from 'node:fs';
import type { Lang } from './locales';

const files = {
  zh: 'last-train.bilingual.srt',
  fr: 'last-train.fr.srt',
  de: 'last-train.de.srt',
  'zh-hant': 'last-train.zh-Hant.srt'
};

// Read the displayed cue from the downloadable file at build time.
export function subtitleSample(lang: Lang) {
  const target = lang === 'en' ? 'zh' : lang;
  const file = 'samples/' + files[target];
  const cue = readFileSync('public/' + file, 'utf8').trim().split(/\r?\n\r?\n/)[1];
  const [number, timing, source, translation] = cue.split(/\r?\n/);
  const [start, end] = timing.split(' --> ');
  return { target, file, number, timing, start, end, source, translation };
}
