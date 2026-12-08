import {
  EXPORT_JOB_STATES,
  type ExportJob,
  type ExportTicket,
} from '../model/exportJob';
import type { SystemSettings } from '../model/settings';
import { z } from './schemas';

/**
 * Development/test-only schemas of the export and settings answers (see
 * `SchemaLoader` in `queryApi.ts`); loaded with a dynamic import, never
 * part of the release bundle. The checks that run in every build are the
 * guards of `model/exportJob.ts` and `model/settings.ts`.
 *
 * Strict on purpose. A job result is exactly `{rows, data}` (plus the
 * `path: null` the reused `link.export` command emits): a `path` string
 * would mean the server wrote a file, which the admin listener never does
 * (ruling D1). The settings body is exactly the allowlist of ruling D5: a
 * key beyond it - a salt, an API key, a DSN - is a contract violation the
 * console must not swallow silently.
 */

const count = z.number().int().min(0);
const jobId = z.string().regex(/^j-\d+$/);

/** `202 {id,state}`. */
export const exportTicketSchema: z.ZodType<ExportTicket> = z.strictObject({
  id: jobId,
  state: z.enum(EXPORT_JOB_STATES),
});

/** The job record of `GET /exports/{id}`. */
export const exportJobSchema: z.ZodType<ExportJob> = z.strictObject({
  id: jobId,
  command: z.enum(['export.analytics', 'export.events', 'link.export']),
  state: z.enum(EXPORT_JOB_STATES),
  progress: z.strictObject({ done: count, total: count }),
  result: z
    .strictObject({
      rows: count,
      path: z.null().optional(),
      data: z.string(),
    })
    .optional(),
  error: z.strictObject({ code: z.string(), message: z.string() }).optional(),
  created_at: z.string(),
  started_at: z.string().optional(),
  finished_at: z.string().optional(),
}) as unknown as z.ZodType<ExportJob>;

/** The body of `GET /settings`. */
export const systemSettingsSchema: z.ZodType<SystemSettings> = z.strictObject({
  version: z.string(),
  backend: z.strictObject({
    metadata: z.string(),
    cache: z.string(),
    analytics: z.string(),
    rate_limit: z.string(),
  }),
  persistent: z.boolean(),
  read_only: z.boolean(),
  shortener: z.strictObject({
    base_domain: z.string(),
    generated_slug_length: count,
    default_redirect_type: z.string(),
    default_expiry_seconds: count.nullable(),
    allow_private_targets: z.boolean(),
    analytics_enabled: z.boolean(),
    max_request_body_bytes: count,
    max_request_target_length: count,
    request_id_max_length: count,
  }),
  privacy: z.strictObject({
    identity_retention_days: count,
    audit_retention_days: count,
    coarse_ip_granularity: z.string(),
    fingerprint_provider: z.string(),
    tracking_enabled: z.boolean(),
    masking: z.string(),
  }),
});
