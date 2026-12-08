import {
  BUCKET_SECONDS,
  formatTimestamp,
  MAX_EPOCH_SECONDS,
  MAX_SERIES_POINTS,
  TIME_BUCKETS,
  type TimeBucket,
  type TimezoneMode,
} from './analytics';

/**
 * Model of the `analytics.overview` result (ADR 0004 §6/§12) and the pure
 * helpers the dashboard pages render it with: the structural check of a
 * received body, the "not collected yet" rule, zero-filling of sparse
 * series, and number / bucket formatting.
 */

/** One bucket of a time series. */
export interface SeriesPoint {
  /** Bucket start, UTC epoch seconds. */
  bucket_start: number;
  /** Events in the bucket; a non-negative integer. */
  count: number;
}

/** The range a result was computed for, as the server applied it. */
export interface OverviewRange {
  /** Range start, UTC epoch seconds (inclusive). */
  from: number;
  /** Range end, UTC epoch seconds (inclusive). */
  to: number;
  /** Bucket of both series. */
  bucket: TimeBucket;
}

/** `analytics.overview` totals; every field is a non-negative integer. */
export interface OverviewTotals {
  /** Redirect attempts in the range (`click_events`). */
  redirects: number;
  /** Redirect attempts that were answered with a redirect. */
  successful_redirects: number;
  /** Redirect attempts that were not. */
  failed_redirects: number;
  /** Links active now; not scoped to the range. */
  active_url_pairs: number;
  /** Distinct visitor profiles seen by tracking in the range. */
  unique_visitor_profiles: number;
  /** Distinct fingerprints seen by tracking in the range. */
  unique_fingerprints: number;
  /** Distinct IP addresses seen by tracking in the range. */
  unique_ips: number;
  /** Tracking events with a raised risk level. */
  suspicious_events: number;
  /** Tracking events classified as bot-like. */
  bot_events: number;
  /** Tracking events with a tampering signal. */
  tampering_events: number;
  /** Fingerprint regeneration attempts. */
  fingerprint_regeneration_attempts: number;
}

/** Whether the tracking-fed numbers of a result are being collected. */
export interface OverviewTracking {
  /**
   * `false`: nothing writes the identity / tracking tables, so the seven
   * tracking totals and the suspicious series are placeholders, not
   * measurements. `true`: they are measured, zeros included.
   */
  available: boolean;
}

/** The `analytics.overview` result. */
export interface AnalyticsOverview {
  /** The applied range: exactly the `from` / `to` / `bucket` requested. */
  range: OverviewRange;
  /** Totals over the range. */
  totals: OverviewTotals;
  /**
   * Time series over the range, ascending. The server zero-fills
   * `redirects` (one point per UTC bucket overlapping the range, weeks on
   * the epoch grid); `suspicious` is empty until tracking data exists.
   */
  series: {
    /** Redirect attempts per bucket. */
    redirects: SeriesPoint[];
    /** Suspicious tracking events per bucket. */
    suspicious: SeriesPoint[];
  };
  /**
   * Explicit statement on tracking collection. The server always sends it
   * (`available: false` until the tracking endpoint writes data). It stays
   * optional here only so that a body without it (a server that predates
   * the field) is still readable; see {@link isTrackingCollected}.
   */
  tracking?: OverviewTracking;
}

/** Path of the overview route below `/admin/api/v1`. */
export const ANALYTICS_OVERVIEW_PATH = '/analytics/overview';

/**
 * Totals fed by the identity / tracking tables, which nothing writes until
 * the public tracking endpoint lands (ADR 0004 §12): until then the server
 * reports `0` for each of them.
 */
export const TRACKING_TOTAL_KEYS = [
  'unique_visitor_profiles',
  'unique_fingerprints',
  'unique_ips',
  'suspicious_events',
  'bot_events',
  'tampering_events',
  'fingerprint_regeneration_attempts',
] as const satisfies readonly (keyof OverviewTotals)[];

/** A total fed by the tracking tables. */
export type TrackingTotalKey = (typeof TRACKING_TOTAL_KEYS)[number];

const TOTAL_KEYS = [
  'redirects',
  'successful_redirects',
  'failed_redirects',
  'active_url_pairs',
  ...TRACKING_TOTAL_KEYS,
] as const satisfies readonly (keyof OverviewTotals)[];

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

/** A timestamp the server can have applied: see `MAX_EPOCH_SECONDS`. */
function isEpochSeconds(value: unknown): value is number {
  return isCount(value) && value <= MAX_EPOCH_SECONDS;
}

/** A finite, non-negative integer (every number of the result is one). */
function isCount(value: unknown): value is number {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0;
}

function isSeries(value: unknown): value is SeriesPoint[] {
  return (
    Array.isArray(value) &&
    value.every(
      (point) =>
        isRecord(point) && isCount(point.bucket_start) && isCount(point.count),
    )
  );
}

/**
 * Structural check of a received `analytics.overview` body. It runs in
 * **every** build (the Zod schema is development/test-only), so that a
 * malformed body becomes the `invalid_response` error state instead of
 * `NaN` on a card or an exception in a render.
 *
 * @param body The parsed JSON body, of any shape.
 * @returns `true` when `range` holds integer `from` / `to` between 0 and
 *   4,000,000,000 (the largest the server accepts, so the largest it can
 *   echo) and a known bucket, all eleven totals are non-negative integers, both series are
 *   arrays of `{bucket_start, count}` with non-negative integers, and
 *   `tracking` is an object with a boolean `available` (the server always
 *   sends it; a body without the key is tolerated).
 *   Unknown keys are tolerated. Never throws.
 */
export function isAnalyticsOverview(body: unknown): body is AnalyticsOverview {
  if (!isRecord(body)) {
    return false;
  }
  const { range, totals, series, tracking } = body;
  if (!isRecord(range) || !isRecord(totals) || !isRecord(series)) {
    return false;
  }
  return (
    isEpochSeconds(range.from) &&
    isEpochSeconds(range.to) &&
    typeof range.bucket === 'string' &&
    (TIME_BUCKETS as readonly string[]).includes(range.bucket) &&
    TOTAL_KEYS.every((key) => isCount(totals[key])) &&
    isSeries(series.redirects) &&
    isSeries(series.suspicious) &&
    (tracking === undefined ||
      (isRecord(tracking) && typeof tracking.available === 'boolean'))
  );
}

/**
 * Tells whether the tracking-fed numbers of a result are measurements.
 *
 * When the result carries `tracking.available` - the server always sends it
 * - that alone decides: `false` means not collected (whatever the numbers,
 * a deployment without a single redirect included), `true` means measured
 * (zeros are real zeros).
 *
 * The fallback below is kept for robustness only. A body without the field
 * (a server that predates it) cannot say "not collected", so the rule is
 * inferred: the tracking numbers are **not collected** when the range
 * has redirects, yet every tracking total is `0` and the suspicious series
 * holds no event. A range with no redirects at all is an ordinary zero
 * (nothing happened, whoever was counting); one non-zero tracking number
 * proves tracking is writing, and from then on its zeros are real.
 *
 * @param overview The result.
 * @returns `false` when the tracking totals must be shown as "not collected
 *   yet" instead of `0`.
 */
export function isTrackingCollected(overview: AnalyticsOverview): boolean {
  if (overview.tracking !== undefined) {
    return overview.tracking.available;
  }
  if (overview.totals.redirects === 0) {
    return true;
  }
  return (
    TRACKING_TOTAL_KEYS.some((key) => overview.totals[key] > 0) ||
    overview.series.suspicious.some((point) => point.count > 0)
  );
}

/**
 * Completes a sparse series with zero buckets so that a chart shows a gap in
 * traffic as zero instead of joining its neighbours.
 *
 * The real server already zero-fills `series.redirects` over exactly the
 * buckets this function produces (from the bucket holding `range.from` to
 * the one holding `range.to`, weeks on the epoch grid), so on its output
 * this is the identity. It is kept as a safety net for a sparse series
 * (another storage backend, an older server); it never moves or drops a
 * received point.
 *
 * Buckets are UTC-aligned (plan.md C3): hours and days on multiples of
 * their length; weeks on whatever phase the returned points share. The
 * input is returned unchanged (sorted) when it cannot be completed safely:
 * a point off the grid, weeks without a point to take the phase from, or a
 * range holding more than `MAX_SERIES_POINTS` buckets.
 *
 * @param points Points as received, in any order.
 * @param range The applied range of the same result.
 * @returns Points in ascending order, one per bucket that overlaps the
 *   range; an empty input stays empty.
 */
export function fillSeries(
  points: readonly SeriesPoint[],
  range: OverviewRange,
): SeriesPoint[] {
  const sorted = [...points].sort(
    (left, right) => left.bucket_start - right.bucket_start,
  );
  const first = sorted[0];
  if (first === undefined) {
    return sorted;
  }
  const step = BUCKET_SECONDS[range.bucket];
  const phase = range.bucket === 'week' ? first.bucket_start % step : 0;
  if (sorted.some((point) => (point.bucket_start - phase) % step !== 0)) {
    return sorted;
  }
  const align = (seconds: number) =>
    Math.floor((seconds - phase) / step) * step + phase;
  const start = Math.min(align(range.from), first.bucket_start);
  const end = Math.max(
    align(range.to),
    sorted[sorted.length - 1]?.bucket_start ?? first.bucket_start,
  );
  const length = (end - start) / step + 1;
  if (length > MAX_SERIES_POINTS + 1) {
    return sorted;
  }
  const counts = new Map(
    sorted.map((point) => [point.bucket_start, point.count]),
  );
  return Array.from({ length }, (_, index) => {
    const bucketStart = start + index * step;
    return { bucket_start: bucketStart, count: counts.get(bucketStart) ?? 0 };
  });
}

/** Locale of every number in the console (matches the tables). */
const NUMBER_LOCALE = 'en-US';

const countFormat = new Intl.NumberFormat(NUMBER_LOCALE, {
  maximumFractionDigits: 0,
});
const compactFormat = new Intl.NumberFormat(NUMBER_LOCALE, {
  notation: 'compact',
  maximumFractionDigits: 1,
});
const percentFormat = new Intl.NumberFormat(NUMBER_LOCALE, {
  style: 'percent',
  maximumFractionDigits: 1,
});

/** Shown where a number does not exist (e.g. a share of nothing). */
export const NO_VALUE = '—';

/**
 * Formats a count in full, with thousands separators.
 *
 * @param value The count.
 * @returns E.g. `1,234,567`; {@link NO_VALUE} for a non-finite input.
 */
export function formatCount(value: number): string {
  return Number.isFinite(value) ? countFormat.format(value) : NO_VALUE;
}

/**
 * Formats a count for a tight space.
 *
 * @param value The count.
 * @returns The full number below 10,000 (`9,999`), else a compact one with
 *   at most one decimal (`12.3K`, `1.2M`, `3.4B`); {@link NO_VALUE} for a
 *   non-finite input. Pair a compact value with {@link formatCount} in a
 *   `title`.
 */
export function formatCompactCount(value: number): string {
  if (!Number.isFinite(value)) {
    return NO_VALUE;
  }
  return Math.abs(value) < 10_000
    ? countFormat.format(value)
    : compactFormat.format(value);
}

/**
 * Formats a share.
 *
 * @param part The numerator.
 * @param total The denominator.
 * @returns E.g. `98.5%`; {@link NO_VALUE} when `total` is zero or an input
 *   is not finite.
 */
export function formatShare(part: number, total: number): string {
  if (!Number.isFinite(part) || !Number.isFinite(total) || total === 0) {
    return NO_VALUE;
  }
  return percentFormat.format(part / total);
}

const utcDateFormat = new Intl.DateTimeFormat(undefined, {
  year: 'numeric',
  month: 'short',
  day: '2-digit',
  timeZone: 'UTC',
});

/**
 * Labels a bucket for an axis, a table row or a readout.
 *
 * Hourly buckets are instants and are shown in the selected timezone mode.
 * Day and week buckets are **UTC** calendar days whatever the mode (the
 * server buckets in UTC), so they are labelled with their UTC date; shifting
 * them into a local zone would name the wrong day.
 *
 * @param bucketStart Bucket start, UTC epoch seconds.
 * @param bucket The bucket size.
 * @param timezone Display timezone mode.
 * @returns E.g. `Mar 03, 2026, 14:00 UTC`, `Mar 03, 2026` or
 *   `Week of Mar 02, 2026`.
 */
export function formatBucketLabel(
  bucketStart: number,
  bucket: TimeBucket,
  timezone: TimezoneMode,
): string {
  if (bucket === 'hour') {
    return formatTimestamp(bucketStart, timezone);
  }
  const date = utcDateFormat.format(new Date(bucketStart * 1000));
  return bucket === 'week' ? `Week of ${date}` : date;
}

const BUCKET_NOUNS: Readonly<Record<TimeBucket, string>> = {
  hour: 'hourly',
  day: 'daily',
  week: 'weekly',
};

/**
 * Describes the range a result belongs to, from the result itself.
 *
 * @param range The applied range of a result.
 * @param timezone Display timezone mode.
 * @returns E.g. `Mar 02, 2026, 10:00 UTC – Mar 03, 2026, 10:00 UTC, hourly
 *   buckets`.
 */
export function describeOverviewRange(
  range: OverviewRange,
  timezone: TimezoneMode,
): string {
  return (
    `${formatTimestamp(range.from, timezone)} – ` +
    `${formatTimestamp(range.to, timezone)}, ` +
    `${BUCKET_NOUNS[range.bucket]} buckets`
  );
}
