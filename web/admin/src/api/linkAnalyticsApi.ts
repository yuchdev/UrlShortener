import type { DateRangeState } from '../model/analytics';
import type {
  LinkAnalyticsRow,
  LinkEventRow,
  LinkVisitorRow,
  ReferrerRow,
} from '../model/linkAnalytics';
import type { QueryParams } from './apiClient';
import type { SchemaLoader } from './queryApi';
import type { QueryScope } from './queryKeys';

/**
 * Per-link analytics routes (ADR 0004 §7), all `GET`. Each route refuses
 * an undeclared parameter with `400 invalid_request`, so exactly these are
 * sent:
 *
 * | Route | Parameters |
 * |---|---|
 * | `/analytics/links` | `page`, `page_size`, `sort_by`, `sort_direction`, `q`, `status`, `tag`, `campaign`, `from`, `to` |
 * | `/analytics/links/{slug}` | `from`, `to` |
 * | `.../{slug}/timeseries` | `from`, `to`, `bucket` |
 * | `.../{slug}/referrers` | `from`, `to`, `page`, `page_size` |
 * | `.../{slug}/visitors` | `page`, `page_size` |
 * | `.../{slug}/events` | `from`, `to`, `status_code`, `page`, `page_size` |
 *
 * `from` / `to` are UTC epoch seconds (at most 4,000,000,000, span at most
 * 366 days); `bucket` is `hour|day|week`. Lists answer with the
 * `{items,total,page,page_size}` envelope, to which three routes add one
 * member each: the list and `visitors` add `tracking: {available}`,
 * `referrers` adds `truncated`. Events are newest first; the route has no
 * sort parameter.
 */

/** Key scope of the analytics list: `['analytics', 'links', params]`. */
export const LINK_ANALYTICS_LIST_SCOPE = [
  'analytics',
  'links',
] as const satisfies QueryScope;

/**
 * Key scope of one link's analytics.
 *
 * @param slug The slug.
 * @param part The read, e.g. `summary` or `events`.
 * @returns `['analytics', 'link', slug, part]`.
 */
export function linkAnalyticsScope(slug: string, part: string): QueryScope {
  return ['analytics', 'link', slug, part];
}

/**
 * The time-range selection as flat key parameters, without the bucket:
 * reads that are not bucketed keep their cache entry when only the bucket
 * changes.
 *
 * @param dateRange The selection.
 * @returns Key parameters (never sent as they are).
 */
export function rangeKeyParams(dateRange: DateRangeState): QueryParams {
  return dateRange.kind === 'preset'
    ? { range: dateRange.preset, tz: dateRange.timezone }
    : { from: dateRange.from, to: dateRange.to, tz: dateRange.timezone };
}

const schemas = () => import('./linkAnalyticsSchemas');

/** Development/test-only item schemas; dropped from a release bundle. */
export const linkAnalyticsRowSchema:
  | SchemaLoader<LinkAnalyticsRow>
  | undefined = import.meta.env.DEV
  ? () => schemas().then((module) => module.linkAnalyticsRowSchema)
  : undefined;

/** See {@link linkAnalyticsRowSchema}. */
export const referrerRowSchema: SchemaLoader<ReferrerRow> | undefined =
  import.meta.env.DEV
    ? () => schemas().then((module) => module.referrerRowSchema)
    : undefined;

/** See {@link linkAnalyticsRowSchema}. */
export const linkVisitorRowSchema: SchemaLoader<LinkVisitorRow> | undefined =
  import.meta.env.DEV
    ? () => schemas().then((module) => module.linkVisitorRowSchema)
    : undefined;

/** See {@link linkAnalyticsRowSchema}. */
export const linkEventRowSchema: SchemaLoader<LinkEventRow> | undefined =
  import.meta.env.DEV
    ? () => schemas().then((module) => module.linkEventRowSchema)
    : undefined;
