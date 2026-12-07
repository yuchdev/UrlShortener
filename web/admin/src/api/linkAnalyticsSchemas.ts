import { IDENTITY_ID_PATTERN } from '../model/identityId';
import type {
  LinkAnalyticsRow,
  LinkEventRow,
  LinkVisitorRow,
  ReferrerRow,
} from '../model/linkAnalytics';
import { z } from './schemas';

/**
 * Development/test-only item schemas of the per-link analytics lists (see
 * `SchemaLoader` in `queryApi.ts`); never shipped in a release bundle.
 * Documented keys are required, unknown keys tolerated. The tracking flag
 * is not an item key: it sits on the list envelope (`ReadOptions.extras`).
 */

const count = z.number().int().min(0);
const serverTime = z.union([z.string(), count]);

/** A row of `GET /analytics/links`. */
export const linkAnalyticsRowSchema: z.ZodType<LinkAnalyticsRow> =
  z.looseObject({
    slug: z.string(),
    url: z.string(),
    created_at: serverTime,
    redirects: count,
    unique_visitors: count,
    unique_ips: count,
    unique_fingerprints: count,
    last_redirect: serverTime.nullable(),
    suspicious_pct: z.number().min(0).max(100),
    status: z.string(),
  });

/** A row of `.../{slug}/referrers`. */
export const referrerRowSchema: z.ZodType<ReferrerRow> = z.looseObject({
  referrer: z.string(),
  count,
});

/**
 * A row of `.../{slug}/visitors` (Admin-only since Task 05.0). Strict on
 * purpose: the visitor is named by its surrogate `visitor_id` and by
 * nothing else, so a stored digest under any key (the former
 * `visitor_id_hash` above all) must fail loudly in development.
 */
export const linkVisitorRowSchema: z.ZodType<LinkVisitorRow> = z.strictObject({
  visitor_id: z.string().regex(IDENTITY_ID_PATTERN),
  first_seen_at: serverTime,
  last_seen_at: serverTime,
  redirect_count: count,
  risk_level: z.string(),
});

/**
 * A row of `.../{slug}/events`. Strict on purpose: the projection is
 * exactly these six keys, and a `client_id_hash` (or any other addition)
 * must fail loudly in development (ADR 0004 §11).
 */
export const linkEventRowSchema: z.ZodType<LinkEventRow> = z.strictObject({
  event_id: z.union([z.string(), count]),
  occurred_at: serverTime,
  status_code: z.number().int(),
  domain: z.string().nullable(),
  referrer: z.string().nullable(),
  user_agent: z.string().nullable(),
});
