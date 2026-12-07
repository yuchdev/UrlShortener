import { z } from 'zod';

import {
  LINK_STATUS_FILTERS,
  MAX_FILTER_TEXT_LENGTH,
  RISK_LEVELS,
  type AdminFilters,
} from '../model/filters';
import {
  MAX_PAGE_SIZE,
  SORT_DIRECTIONS,
  type PageExtra,
  type PageRequest,
  type PageResponse,
} from '../model/pagination';
import {
  MAX_RANGE_SECONDS,
  TIME_BUCKETS,
  type TimeRange,
} from '../model/analytics';
import type { KnownApiErrorCode } from './apiClient';

/**
 * Zod schemas of the shared wire shapes (plan.md C3/C4).
 *
 * **Development and test only.** Application code must not import this
 * module statically: `queryApi.ts` loads it with a dynamic `import()` behind
 * `import.meta.env.DEV`, so neither Zod nor the parsing cost reaches a
 * production bundle. Tests import it directly.
 */

export { z };

/**
 * Codes the admin listener itself puts in an error envelope: the as-built
 * command codes plus the transport-only ones (ADR 0004 §7).
 */
export const SERVER_ERROR_CODES = [
  'invalid_request',
  'not_found',
  'slug_conflict',
  'reserved_slug',
  'invalid_url',
  'invalid_slug',
  'not_authorized',
  'unsupported',
  'busy',
  'repository',
  'internal_error',
  'not_authenticated',
  'csrf_failed',
  'unsupported_media_type',
  'rate_limited',
] as const satisfies readonly KnownApiErrorCode[];

/** An error code the server can send. */
export type ServerErrorCode = (typeof SERVER_ERROR_CODES)[number];

/** The single error envelope `{error:{code,message,request_id}}`. */
export const errorEnvelopeSchema = z.object({
  error: z.object({
    code: z.enum(SERVER_ERROR_CODES),
    message: z.string(),
    request_id: z.string(),
  }),
});

/** Parsed error envelope. */
export type ErrorEnvelope = z.infer<typeof errorEnvelopeSchema>;

/** Query parameters of a list request (`page_request`). */
export const pageRequestSchema = z.strictObject({
  page: z.number().int().min(1),
  page_size: z.number().int().min(1).max(MAX_PAGE_SIZE),
  sort_by: z.string().min(1).optional(),
  sort_direction: z.enum(SORT_DIRECTIONS).optional(),
}) satisfies z.ZodType<PageRequest>;

/**
 * The list envelope (`page_response`). Strict on purpose: an extra or
 * renamed envelope field means the two sides drifted apart, and should fail
 * loudly in development instead of rendering an empty table.
 *
 * A route that adds a member beside `items` declares it in `extras`; the
 * member is then required, and still refused on every other route.
 *
 * @typeParam T Zod type of one item.
 * @param item Schema of one item.
 * @param extras Envelope members this route adds: `tracking`
 *   (`{available: boolean}`) and / or `truncated` (boolean).
 * @returns Schema of `PageResponse<item>`.
 */
export function pageResponseSchema<T extends z.ZodType>(
  item: T,
  extras: readonly PageExtra[] = [],
): z.ZodType<PageResponse<z.output<T>>> {
  return z.strictObject({
    items: z.array(item),
    total: z.number().int().min(0),
    page: z.number().int().min(1),
    page_size: z.number().int().min(1).max(MAX_PAGE_SIZE),
    ...(extras.includes('tracking')
      ? { tracking: z.strictObject({ available: z.boolean() }) }
      : {}),
    ...(extras.includes('truncated') ? { truncated: z.boolean() } : {}),
    // The shape depends on `extras` at run time; the declared type is the
    // envelope with both members optional.
  }) as unknown as z.ZodType<PageResponse<z.output<T>>>;
}

/** The wire time range (`time_range`): no `minute` bucket, 366-day cap. */
export const timeRangeSchema = z
  .strictObject({
    from: z.number().int().min(0),
    to: z.number().int().min(0),
    bucket: z.enum(TIME_BUCKETS),
    timezone: z.string().min(1),
  })
  .refine((range) => range.from <= range.to, {
    message: 'from must not be after to',
  })
  .refine((range) => range.to - range.from <= MAX_RANGE_SECONDS, {
    message: 'range must not exceed 366 days',
  }) satisfies z.ZodType<TimeRange>;

const filterText = z.string().min(1).max(MAX_FILTER_TEXT_LENGTH);
const filterCode = z.string().regex(/^[A-Za-z0-9_-]{1,64}$/);
const filterDomain = z
  .string()
  .regex(/^[a-z0-9](?:[a-z0-9.-]{0,251}[a-z0-9])?$/);

/** The shared filter model (`admin_filter_parser` vocabulary). */
export const adminFiltersSchema = z.strictObject({
  short_code: filterCode.optional(),
  target_domain: filterDomain.optional(),
  status: z.enum(LINK_STATUS_FILTERS).optional(),
  tag: filterText.optional(),
  campaign: filterText.optional(),
  q: filterText.optional(),
  visitor_profile_id: filterCode.optional(),
  fingerprint_id: filterCode.optional(),
  ip_id: filterCode.optional(),
  referrer_domain: filterDomain.optional(),
  risk_level: z.enum(RISK_LEVELS).optional(),
}) satisfies z.ZodType<AdminFilters>;

/**
 * One line describing why a value failed a schema: paths and messages only,
 * never the offending values.
 *
 * @param error The Zod failure.
 * @returns E.g. `total: invalid_type; items.0.slug: invalid_type`.
 */
export function describeSchemaError(error: z.ZodError): string {
  return error.issues
    .slice(0, 5)
    .map((issue) => {
      const path = issue.path.map(String).join('.');
      return path === '' ? issue.code : `${path}: ${issue.code}`;
    })
    .join('; ');
}
