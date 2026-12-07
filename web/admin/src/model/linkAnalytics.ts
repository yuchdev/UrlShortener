import { MAX_EPOCH_SECONDS, type TimeBucket } from './analytics';
import type { SeriesPoint } from './analyticsOverview';
import { LINK_SORT_FIELDS, type PaginationConfig } from './pagination';

/**
 * Per-link analytics (`analytics.links`, `analytics.link`,
 * `.link_timeseries`, `.link_referrers`, `.link_visitors`, `.link_events`;
 * ADR 0004 §6/§7 and the Task 04.0 backend spec 02).
 *
 * Reconciled against the real listener (2026-12-02) and pinned there by
 * `e2e/link-analytics-contract.spec.ts`:
 *
 *  - `created_at` / `updated_at` / `last_redirect` are RFC 3339 strings
 *    (`last_redirect` may be `null`); `bucket_start` / `occurred_at` are
 *    UTC epoch seconds. Both forms are accepted everywhere.
 *  - Whether tracking is collected is stated once per answer, never per
 *    row: `tracking: {available}` sits beside `items` on the list and on
 *    the visitor list, and inside the summary. Referrers and events are
 *    real click-event data and carry no such flag.
 *  - On the list `redirects` / `last_redirect` are lifetime figures; in
 *    the summary `redirects` counts the requested range and
 *    `last_redirect` stays a lifetime figure.
 */

/** A server timestamp in either accepted form. */
export type ServerTime = string | number;

/** The server's statement on tracking collection (Task 03.0 semantics). */
export interface TrackingFlag {
  /** `false`: the tracking-fed numbers are placeholders, not measurements. */
  available: boolean;
}

/** Numbers fed by the identity / tracking tables (Tasks 05.0 / 06.0). */
export interface LinkTrackingNumbers {
  /** Distinct visitor profiles. */
  unique_visitors: number;
  /** Distinct IP addresses. */
  unique_ips: number;
  /** Distinct fingerprints. */
  unique_fingerprints: number;
  /** Share of suspicious events, in percent (`0`-`100`). */
  suspicious_pct: number;
}

/**
 * One row of `GET /analytics/links`. A row carries no `tracking` key: the
 * flag is on the envelope (`PageResponse.tracking`).
 */
export interface LinkAnalyticsRow extends LinkTrackingNumbers {
  /** The short code. */
  slug: string;
  /** Redirect target. Untrusted text. */
  url: string;
  /** Creation time. */
  created_at: ServerTime;
  /**
   * Redirects: the lifetime count on the list, the count inside the
   * requested range in a {@link LinkSummary}.
   */
  redirects: number;
  /** Latest redirect ever (lifetime), or `null` when never used. */
  last_redirect: ServerTime | null;
  /** Lifecycle state. */
  status: string;
}

/**
 * `GET /analytics/links/{slug}`: the row's keys with `redirects` counted
 * inside the requested range, plus `updated_at` and the tracking flag.
 */
export interface LinkSummary extends LinkAnalyticsRow {
  /** Last modification time. */
  updated_at: ServerTime;
  /** Whether the tracking-fed numbers are measurements. Always sent. */
  tracking: TrackingFlag;
}

/** One row of `GET /analytics/links/{slug}/referrers`. */
export interface ReferrerRow {
  /**
   * The referring site: the origin of the referrer (`scheme://host[:port]`,
   * `http` / `https` only) as the server reduced it - never a path, query
   * string, fragment or credentials. Empty for direct traffic and for any
   * referrer that is not an `http(s)` URL. Still untrusted text.
   */
  referrer: string;
  /** Redirects that carried it. */
  count: number;
}

/**
 * One row of `GET /analytics/links/{slug}/visitors`. The route is a
 * visitor traversal and therefore Admin-only since Task 05.0 (ADR 0004
 * §11): a read-only session gets `403 not_authorized` and is shown the
 * aggregate unique-visitor count of the summary instead.
 */
export interface LinkVisitorRow {
  /**
   * Opaque surrogate id of the visitor profile (32 lowercase hex digits);
   * links to the profile's explorer page. Never a stored digest.
   */
  visitor_id: string;
  /** First time seen on this link. */
  first_seen_at: ServerTime;
  /** Latest time seen on this link. */
  last_seen_at: ServerTime;
  /** Redirects by this visitor. */
  redirect_count: number;
  /** `low|medium|high|critical`. */
  risk_level: string;
}

/**
 * One row of `GET /analytics/links/{slug}/events`: exactly these six keys.
 * There is no `client_id_hash` (ADR 0004 §11) and none is ever shown.
 */
export interface LinkEventRow {
  /** Event id. */
  event_id: string | number;
  /** When the redirect was attempted. */
  occurred_at: ServerTime;
  /** HTTP status the redirect answered with. */
  status_code: number;
  /** Host the request was made to. Untrusted text. */
  domain: string | null;
  /** Referring site, reduced like {@link ReferrerRow.referrer}. Untrusted text. */
  referrer: string | null;
  /** Client user agent. Untrusted text. */
  user_agent: string | null;
}

/** The range a result was requested for. */
export interface AppliedRange {
  /** Range start, UTC epoch seconds. */
  from: number;
  /** Range end, UTC epoch seconds. */
  to: number;
  /** Bucket of the request (meaningful for the time series only). */
  bucket: TimeBucket;
}

/** Path of the per-link analytics list below `/admin/api/v1`. */
export const LINK_ANALYTICS_PATH = '/analytics/links';

/** A sub-resource of one link's analytics. */
export type LinkAnalyticsPart =
  | 'timeseries'
  | 'referrers'
  | 'visitors'
  | 'events';

/**
 * API path of one link's analytics.
 *
 * @param slug A slug; encoded as one path segment.
 * @param part Sub-resource, or omitted for the summary.
 * @returns The path below `/admin/api/v1`.
 */
export function linkAnalyticsPath(
  slug: string,
  part?: LinkAnalyticsPart,
): string {
  const base = `${LINK_ANALYTICS_PATH}/${encodeURIComponent(slug)}`;
  return part === undefined ? base : `${base}/${part}`;
}

/** Pagination of the analytics list (`link.list` sort fields). */
export const LINK_ANALYTICS_PAGINATION = {
  sortFields: LINK_SORT_FIELDS,
  defaultSortBy: 'created_at',
  defaultSortDirection: 'desc',
} as const satisfies PaginationConfig<(typeof LINK_SORT_FIELDS)[number]>;

/** Pagination of the referrer table (`ref_page`, `ref_page_size`). */
export const REFERRER_PAGINATION = {
  sortFields: [],
  defaultPageSize: 25,
  prefix: 'ref_',
} as const satisfies PaginationConfig<never>;

/** Pagination of the visitor table (`vis_page`, `vis_page_size`). */
export const VISITOR_PAGINATION = {
  sortFields: [],
  defaultPageSize: 25,
  prefix: 'vis_',
} as const satisfies PaginationConfig<never>;

/** Pagination of the event table (`ev_page`, `ev_page_size`). */
export const EVENT_PAGINATION = {
  sortFields: [],
  defaultPageSize: 25,
  prefix: 'ev_',
} as const satisfies PaginationConfig<never>;

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isCount(value: unknown): value is number {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0;
}

function isServerTime(value: unknown): value is ServerTime {
  return typeof value === 'string' || isCount(value);
}

/**
 * Reads a server timestamp.
 *
 * @param value An RFC 3339 string or UTC epoch seconds (or anything else).
 * @returns UTC epoch seconds, or `undefined` when the value is absent,
 *   unparsable or beyond the server's 4,000,000,000 cap.
 */
export function parseServerTime(value: unknown): number | undefined {
  let seconds: number | undefined;
  if (typeof value === 'number') {
    seconds = value;
  } else if (typeof value === 'string' && value !== '') {
    const millis = Date.parse(value);
    seconds = Number.isNaN(millis) ? undefined : Math.floor(millis / 1000);
  }
  return seconds !== undefined &&
    Number.isFinite(seconds) &&
    seconds >= 0 &&
    seconds <= MAX_EPOCH_SECONDS
    ? seconds
    : undefined;
}

/**
 * Structural check of a `tracking` member.
 *
 * @param value Any value.
 * @returns `true` for an object whose `available` is a boolean.
 */
export function isTrackingFlag(value: unknown): value is TrackingFlag {
  return isRecord(value) && typeof value.available === 'boolean';
}

/**
 * Structural check of a received link summary; runs in every build.
 *
 * @param body The parsed JSON body, of any shape.
 * @returns `true` when the rendered fields have the right types: counts
 *   are non-negative integers, `suspicious_pct` is a number in `0..100`,
 *   and `tracking` holds a boolean `available` (the flag is required: a
 *   summary without it is refused rather than guessed at). Unknown keys
 *   are tolerated. Never throws.
 */
export function isLinkSummary(body: unknown): body is LinkSummary {
  if (!isRecord(body)) {
    return false;
  }
  const { tracking, suspicious_pct: pct, last_redirect: last } = body;
  return (
    typeof body.slug === 'string' &&
    typeof body.url === 'string' &&
    typeof body.status === 'string' &&
    isServerTime(body.created_at) &&
    isServerTime(body.updated_at) &&
    isCount(body.redirects) &&
    isCount(body.unique_visitors) &&
    isCount(body.unique_ips) &&
    isCount(body.unique_fingerprints) &&
    typeof pct === 'number' &&
    pct >= 0 &&
    pct <= 100 &&
    (last === null || isServerTime(last)) &&
    isTrackingFlag(tracking)
  );
}

/**
 * Structural check of a received time series; runs in every build.
 *
 * @param body The parsed JSON body, of any shape.
 * @returns `true` for `{buckets: [{bucket_start, count}]}` with a parsable
 *   `bucket_start` and a non-negative integer `count` in every entry.
 */
export function isLinkTimeseries(
  body: unknown,
): body is { buckets: { bucket_start: ServerTime; count: number }[] } {
  return (
    isRecord(body) &&
    Array.isArray(body.buckets) &&
    body.buckets.every(
      (point) =>
        isRecord(point) &&
        parseServerTime(point.bucket_start) !== undefined &&
        isCount(point.count),
    )
  );
}

/**
 * Converts a checked time series to chart points.
 *
 * @param body A body {@link isLinkTimeseries} accepted.
 * @returns Points with `bucket_start` in UTC epoch seconds.
 */
export function toSeriesPoints(body: {
  buckets: { bucket_start: ServerTime; count: number }[];
}): SeriesPoint[] {
  return body.buckets.map((point) => ({
    bucket_start: parseServerTime(point.bucket_start) ?? 0,
    count: point.count,
  }));
}

/**
 * Formats `suspicious_pct`.
 *
 * @param value Percent, `0..100`.
 * @returns E.g. `12.5%`; `0%` for zero.
 */
export function formatPercent(value: number): string {
  return `${String(Math.round(value * 10) / 10)}%`;
}

/** Lowest and highest HTTP status the event filter accepts. */
export const STATUS_CODE_RANGE = { min: 100, max: 599 } as const;

/**
 * Parses the status-code filter of the event table.
 *
 * @param text The draft or URL value.
 * @returns The code for a three-digit integer in `100..599`; `undefined`
 *   for anything else.
 */
export function parseStatusCode(text: string | undefined): number | undefined {
  if (text === undefined || !/^[1-5]\d\d$/.test(text)) {
    return undefined;
  }
  return Number(text);
}
