import { z } from 'astro/zod';

const text = z.string().trim().min(1);
const localized = z.object({
  category: text, summary: text, headline: text, description: text, cost: text,
  steps: z.array(text).min(1), notes: z.array(text).min(1),
});

// Public catalog metadata only. Purchase links and private delivery are separate.
const freeProduct = z.strictObject({
  tier: z.literal('free'),
  name: text, platform: text, type: z.enum(['desktop', 'extension', 'skill', 'mcp', 'template', 'web']),
  status: z.enum(['public', 'private-beta']).default('public'),
  github: z.string().regex(/^https:\/\/github\.com\/[\w.-]+\/[\w.-]+$/).optional(),
  asset: z.string().regex(/^[\w.-]+$/).optional(),
  webUrl: z.url({ protocol: /^https$/, hostname: z.regexes.domain }).refine(value => {
    const url = new URL(value);
    return !url.username && !url.password && !url.search;
  }, 'Use a public app URL without credentials or query parameters.').optional(),
  version: z.string().regex(/^v[\d.]+$/),
  published: z.iso.date(),
  image: z.string().regex(/^media\/[\w.-]+$/),
  en: localized, zh: localized, fr: localized, de: localized, 'zh-hant': localized,
  changes: z.array(z.object({
    date: z.iso.date(), version: text,
    en: text, zh: text, fr: text, de: text, 'zh-hant': text
  })).min(1)
}).refine(t => t.status === 'private-beta' ? !t.github && !t.asset && !t.webUrl : !!t.github,
  'Public tools need a GitHub repository. Omit github, asset and webUrl for private betas.')
  .refine(t => t.type === 'web' ? !t.asset : !t.webUrl,
    'Web apps may have a webUrl instead of a release asset.');

// Paid catalog entries cannot carry content, downloads, releases or asset locations.
const teaser = z.strictObject({summary:text});
const paidProduct = z.strictObject({
  tier:z.literal('paid'), name:text, published:z.iso.date(),
  status:z.enum(['public','private-beta']),
  en:teaser, zh:teaser, fr:teaser, de:teaser, 'zh-hant':teaser,
});
export const productSchema = z.union([freeProduct,paidProduct]);
type Product = z.infer<typeof productSchema>;

export function productAccess(data: Product) {
  if (data.tier === 'paid' || data.status !== 'public' || !data.github) return;
  const guide = data.github + '#installation';
  if (data.webUrl) return { kind:'launch', href:data.webUrl, guide } as const;
  if (data.asset) return { kind:'download', href:data.github + '/releases/download/' + data.version + '/' + data.asset } as const;
  return { kind:'guide', href:guide } as const;
}

export function productMetadata(data: Product) {
  if (data.tier === 'paid') return {};
  const access = productAccess(data);
  const template = data.type === 'template';
  return {
    '@type': template ? 'DigitalDocument' : data.type === 'web' ? 'WebApplication' : 'SoftwareApplication',
    ...(template ? { version:data.version } : {
      operatingSystem:data.platform, applicationCategory:'UtilitiesApplication', softwareVersion:data.version
    }),
    ...(access?.kind === 'download' && { [template ? 'contentUrl' : 'downloadUrl']:access.href }),
    ...(access?.kind === 'launch' && { sameAs:access.href }),
    ...(access?.kind === 'guide' && { usageInfo:access.href })
  };
}
