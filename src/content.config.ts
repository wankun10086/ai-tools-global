import { defineCollection } from 'astro:content';
import { glob } from 'astro/loaders';
import { z } from 'astro/zod';

const text = z.string().trim().min(1);
const localized = z.object({
  category: text, summary: text, headline: text, description: text, cost: text,
  steps: z.array(text).min(1), notes: z.array(text).min(1),
});
const tools = defineCollection({
  loader: glob({ pattern: '*.json', base: './src/content/tools' }),
  schema: z.object({
    name: text, platform: text, type: z.enum(['desktop', 'extension', 'skill', 'mcp']),
    status: z.enum(['public', 'private-beta']).default('public'),
    github: z.string().regex(/^https:\/\/github\.com\/[\w.-]+\/[\w.-]+$/).optional(),
    asset: z.string().regex(/^[\w.-]+$/).optional(),
    version: z.string().regex(/^v[\d.]+$/),
    published: z.iso.date(), featured: z.boolean().default(false),
    image: z.string().regex(/^media\/[\w.-]+$/),
    en: localized, zh: localized,
    changes: z.array(z.object({ date: z.iso.date(), version: text, en: text, zh: text })).min(1)
  }).refine(t => t.status === 'private-beta' ? !t.github && !t.asset : !!t.github,
    'Public tools need a GitHub repository. Omit github and asset for private betas.')
});
export const collections = { tools };
