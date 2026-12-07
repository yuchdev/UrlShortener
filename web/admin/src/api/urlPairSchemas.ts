import { URL_PAIR_STATUSES, type UrlPair } from '../model/urlPairs';
import { z } from './schemas';

/**
 * Development/test-only schema of a URL-pair list item (see `SchemaLoader`
 * in `queryApi.ts`); it is loaded with a dynamic import and never ships in
 * the release bundle.
 *
 * The documented `LinkView` keys are required; unknown keys are tolerated,
 * so an additive server change does not break the console.
 */
export const urlPairSchema: z.ZodType<UrlPair> = z.looseObject({
  id: z.string(),
  slug: z.string(),
  url: z.string(),
  short_url: z.string(),
  created_at: z.string(),
  updated_at: z.string(),
  expires_at: z.string().nullable(),
  status: z.enum(URL_PAIR_STATUSES),
  redirect_type: z.string(),
  tags: z.array(z.string()),
  metadata: z.record(z.string(), z.string()),
  campaign: z
    .looseObject({
      name: z.string().optional(),
      source: z.string().optional(),
      medium: z.string().optional(),
      term: z.string().optional(),
      content: z.string().optional(),
      id: z.string().optional(),
    })
    .nullable(),
  stats: z.looseObject({
    total_redirects: z.number().int().min(0),
    redirects_24h: z.number().int().min(0),
    redirects_7d: z.number().int().min(0),
    last_accessed_at: z.string().nullable(),
  }),
});
