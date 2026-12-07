import { HttpResponse } from 'msw';

import {
  BUCKET_SECONDS,
  MAX_EPOCH_SECONDS,
  MAX_RANGE_SECONDS,
  TIME_BUCKETS,
  type TimeBucket,
} from '../../model/analytics';
import type {
  AnalyticsOverview,
  OverviewRange,
  OverviewTotals,
  SeriesPoint,
} from '../../model/analyticsOverview';
import {
  apiErrorResponse,
  mockBackend,
  rejectIfRateLimited,
  rejectUnlessAuthorized,
} from './mockBackend';

/**
 * Mock of `GET /admin/api/v1/analytics/overview` (-> `analytics.overview`).
 *
 * **Reconciled against the real listener** (2026-12-02; pinned by
 * `e2e/analytics-overview-contract.spec.ts`, which fails when the two
 * drift):
 *
 *  - session first (`401 not_authenticated`), then the per-session request
 *    budget (`429 rate_limited` with `Retry-After: <seconds>`), then
 *    parsing;
 *  - accepted parameters: `from`, `to`, `bucket`, `timezone`, `slug`,
 *    `link_id`; any other name is `400 invalid_request` "unknown query
 *    parameter: <name>", a repeated one "duplicate query parameter:
 *    <name>";
 *  - `from` / `to`: both or neither ("from and to must be supplied
 *    together"); non-negative integer UTC epoch seconds ("from and to must
 *    be epoch seconds"), neither above 4,000,000,000 ("from and to must
 *    not exceed the maximum epoch", checked before the order), both
 *    inclusive, `from <= to` ("from must not be after to"), span at most
 *    366 days ("range must not exceed 366 days").
 *    Omitted: `to` = now, `from` = `to` - 24 h;
 *  - `bucket`: exactly `hour|day|week` (default `day`); anything else,
 *    `minute`, an empty value and another letter case included, is "bucket
 *    must be hour, day or week";
 *  - `timezone`: 1-64 characters of `[A-Za-z0-9_+-/]` without a leading or
 *    trailing `/`, else "timezone is not a valid name". The name is not
 *    looked up (an unknown zone is accepted); bucketing stays UTC;
 *  - `200` body: `{range:{from,to,bucket}, totals:{...11 counts},
 *    series:{redirects:[{bucket_start,count}], suspicious:[...]}}`; `range`
 *    echoes exactly the applied values (no `timezone`). `series.redirects`
 *    is **zero-filled**: one point per UTC bucket from the one holding
 *    `from` to the one holding `to`, ascending, weeks on the epoch grid
 *    (Thursdays) - also for a range, or a database, without a single
 *    event. `series.suspicious` is `[]` and the seven tracking totals are
 *    `0` until tracking exists;
 *  - `tracking: {available: boolean}` is **always present**: `false` until
 *    the tracking endpoint writes data (so today, also for a deployment
 *    without a single redirect), `true` afterwards. The mock answers
 *    `false` by default; `mockAnalytics.setTracking` switches to `true`, or
 *    to no key at all (a server that predates the field, for the client's
 *    fallback).
 */

/** Totals of an empty database. */
export const ZERO_TOTALS: OverviewTotals = {
  redirects: 0,
  successful_redirects: 0,
  failed_redirects: 0,
  active_url_pairs: 0,
  unique_visitor_profiles: 0,
  unique_fingerprints: 0,
  unique_ips: 0,
  suspicious_events: 0,
  bot_events: 0,
  tampering_events: 0,
  fingerprint_regeneration_attempts: 0,
};

/**
 * Bucket starts overlapping a range, UTC aligned (weeks on the epoch grid).
 *
 * @param range The range.
 * @returns Ascending bucket starts.
 */
export function bucketStarts(range: OverviewRange): number[] {
  const step = BUCKET_SECONDS[range.bucket];
  const first = Math.floor(range.from / step) * step;
  const starts: number[] = [];
  for (let start = first; start <= range.to; start += step) {
    starts.push(start);
  }
  return starts;
}

/** Parts of a fixture to replace. */
export interface OverviewOverrides {
  /** Totals to replace (the rest keep their fixture value). */
  totals?: Partial<OverviewTotals>;
  /** Replaces the redirect series. */
  redirects?: SeriesPoint[];
  /** Replaces the suspicious series. */
  suspicious?: SeriesPoint[];
}

/**
 * Builds a populated result the way the server answers before the tracking
 * tables exist: real redirect numbers, every tracking total `0`, an empty
 * suspicious series. The `tracking` key is added by the response function
 * (see `mockAnalytics.setTracking`), not here.
 *
 * @param range The applied range.
 * @param overrides Parts to replace.
 * @returns The fixture. Bucket `i` holds `10 + (i * 7) % 40` redirects,
 *   except every fifth bucket, which holds `0` (the server zero-fills).
 */
export function makeOverview(
  range: OverviewRange,
  overrides: OverviewOverrides = {},
): AnalyticsOverview {
  const redirects =
    overrides.redirects ??
    bucketStarts(range).map((start, index) => ({
        bucket_start: start,
        count: index % 5 === 4 ? 0 : 10 + ((index * 7) % 40),
      }));
  const total = redirects.reduce((sum, point) => sum + point.count, 0);
  const failed = Math.floor(total / 10);
  return {
    range,
    totals: {
      ...ZERO_TOTALS,
      redirects: total,
      successful_redirects: total - failed,
      failed_redirects: failed,
      active_url_pairs: 113,
      ...overrides.totals,
    },
    series: {
      redirects,
      suspicious: overrides.suspicious ?? [],
    },
  };
}

/**
 * Builds the result of an empty database (or of a range without events).
 *
 * @param range The applied range.
 * @returns Zero totals, a zero-filled redirect series and no suspicious
 *   points - what the real server sends.
 */
export function makeEmptyOverview(range: OverviewRange): AnalyticsOverview {
  return {
    range,
    totals: { ...ZERO_TOTALS },
    series: {
      redirects: bucketStarts(range).map((start) => ({
        bucket_start: start,
        count: 0,
      })),
      suspicious: [],
    },
  };
}

type OverviewFactory = (range: OverviewRange) => AnalyticsOverview;

let factory: OverviewFactory = makeOverview;
let trackingAvailable: boolean | undefined = false;

/** Test-facing controls of the overview mock. */
export const mockAnalytics = {
  /** Restores the populated default; called after each test. */
  reset(): void {
    factory = makeOverview;
    trackingAvailable = false;
  },
  /**
   * Sets the `tracking: {available}` every result carries. The default is
   * `false`, which is what the server sends until tracking writes data.
   *
   * @param available The value to report, or `undefined` to leave the key
   *   out, as a server that predates the field does.
   */
  setTracking(available: boolean | undefined): void {
    trackingAvailable = available;
  },
  /** Answers every request with the result `next` builds for its range. */
  respondWith(next: OverviewFactory): void {
    factory = next;
  },
  /** Answers like an empty database. */
  empty(): void {
    factory = makeEmptyOverview;
  },
};

const ACCEPTED = new Set(['from', 'to', 'bucket', 'timezone', 'slug', 'link_id']);

function invalid(message: string): Response {
  return apiErrorResponse(400, 'invalid_request', message);
}

const TIMEZONE_NAME = /^(?!\/)[A-Za-z0-9_+/-]{1,64}(?<!\/)$/;

function parseSeconds(value: string): number | undefined {
  if (!/^\d{1,15}$/.test(value)) {
    return undefined;
  }
  return Number(value);
}

/**
 * Answers one overview request.
 *
 * @param request The request, already recorded by the handler.
 * @param nowMs "Now" for an omitted `to`.
 * @returns The `200` result or an error in the common envelope.
 */
export function analyticsOverviewResponse(
  request: Request,
  nowMs: number = Date.now(),
): Response {
  const rejection = rejectUnlessAuthorized(request) ?? rejectIfRateLimited();
  if (rejection !== null) {
    return rejection;
  }
  if (mockBackend.session?.permissions.includes('analytics:read') !== true) {
    return apiErrorResponse(403, 'not_authorized', 'not authorized');
  }
  const params = new URL(request.url).searchParams;
  const seen = new Set<string>();
  for (const name of params.keys()) {
    if (!ACCEPTED.has(name)) {
      return invalid(`unknown query parameter: ${name}`);
    }
    if (seen.has(name)) {
      return invalid(`duplicate query parameter: ${name}`);
    }
    seen.add(name);
  }

  const rawFrom = params.get('from');
  const rawTo = params.get('to');
  if ((rawFrom === null) !== (rawTo === null)) {
    return invalid('from and to must be supplied together');
  }
  let to = Math.floor(nowMs / 1000);
  let from = Math.max(0, to - 86_400);
  if (rawFrom !== null && rawTo !== null) {
    const parsedFrom = parseSeconds(rawFrom);
    const parsedTo = parseSeconds(rawTo);
    if (parsedFrom === undefined || parsedTo === undefined) {
      return invalid('from and to must be epoch seconds');
    }
    if (parsedFrom > MAX_EPOCH_SECONDS || parsedTo > MAX_EPOCH_SECONDS) {
      return invalid('from and to must not exceed the maximum epoch');
    }
    from = parsedFrom;
    to = parsedTo;
  }
  if (from > to) {
    return invalid('from must not be after to');
  }
  if (to - from > MAX_RANGE_SECONDS) {
    return invalid('range must not exceed 366 days');
  }

  let bucket: TimeBucket = 'day';
  const rawBucket = params.get('bucket');
  if (rawBucket !== null) {
    const parsed = (TIME_BUCKETS as readonly string[]).includes(rawBucket)
      ? (rawBucket as TimeBucket)
      : undefined;
    if (parsed === undefined) {
      return invalid('bucket must be hour, day or week');
    }
    bucket = parsed;
  }
  const timezone = params.get('timezone');
  if (timezone !== null && !TIMEZONE_NAME.test(timezone)) {
    return invalid('timezone is not a valid name');
  }

  const result = factory({ from, to, bucket });
  return HttpResponse.json(
    trackingAvailable === undefined
      ? result
      : { ...result, tracking: { available: trackingAvailable } },
  );
}
