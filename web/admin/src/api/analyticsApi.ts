import type { AnalyticsOverview } from '../model/analyticsOverview';
import type { SchemaLoader } from './queryApi';
import type { QueryScope } from './queryKeys';

/**
 * `GET /admin/api/v1/analytics/overview` (-> `analytics.overview`,
 * ADR 0004 §6/§7), read through `useTimeRangeQuery` (see
 * `hooks/useAnalyticsOverview.ts`).
 *
 * Query parameters: `from`, `to` (UTC epoch seconds, `to` inclusive),
 * `bucket` (`hour|day|week`) and `timezone` (IANA name; accepted, bucketing
 * stays UTC). Nothing else is sent: the route refuses any undeclared or
 * repeated parameter with `400 invalid_request`.
 *
 * Reconciled against the real listener (see
 * `e2e/analytics-overview-contract.spec.ts`): `range` echoes exactly what
 * was sent; `series.redirects` arrives zero-filled and ascending, one point
 * per UTC bucket overlapping the range (weeks on the epoch grid, i.e.
 * starting on Thursdays); `429 rate_limited` carries `Retry-After`.
 */

/** Path of the overview route below `/admin/api/v1`. */
export { ANALYTICS_OVERVIEW_PATH } from '../model/analyticsOverview';

/** Key scope of the overview query: `['analytics', 'overview', params]`. */
export const ANALYTICS_OVERVIEW_SCOPE = [
  'analytics',
  'overview',
] as const satisfies QueryScope;

/** How long an overview result counts as fresh. */
export const ANALYTICS_OVERVIEW_STALE_MS = 30_000;

/**
 * Development/test-only body schema; in a release build the loader (and the
 * schema module with it) is dropped from the bundle. The structural check
 * that runs in every build is `isAnalyticsOverview` (model).
 */
export const analyticsOverviewSchema:
  | SchemaLoader<AnalyticsOverview>
  | undefined = import.meta.env.DEV
  ? () =>
      import('./analyticsSchemas').then(
        (module) => module.analyticsOverviewSchema,
      )
  : undefined;
