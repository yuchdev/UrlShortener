import { HttpResponse } from 'msw';

import type {
  LinkAnalyticsRow,
  LinkEventRow,
  LinkSummary,
  LinkVisitorRow,
  ReferrerRow,
} from '../../model/linkAnalytics';
import type { UrlPair } from '../../model/urlPairs';
import {
  apiErrorResponse,
  mockBackend,
  rejectIfRateLimited,
  rejectUnlessAuthorized,
} from './mockBackend';
import { MOCK_SLUG_PATTERN, mockUrlPairs } from './urlPairs';

/**
 * Mock of the per-link analytics routes, reconciled against the real
 * admin listener (2026-12-02) and pinned there by
 * `e2e/link-analytics-contract.spec.ts`; if that spec fails, this mock no
 * longer describes the backend.
 *
 * Common rules: session first (`401`), then the per-session read budget
 * (`429` + `Retry-After`), then the slug grammar (`400 invalid_request`),
 * then a strict query string - any name the route does not declare, a
 * repeated name or a malformed value is `400 invalid_request` - then the
 * link (`404 not_found`, "link not found").
 *
 * Declared parameters: see `api/linkAnalyticsApi.ts`. `from` / `to` are
 * integer UTC epoch seconds, `0..4,000,000,000`, `from <= to`, span at
 * most 366 days, both or neither; `bucket` is `hour|day|week` (`day` when
 * omitted); `page >= 1`, `page_size` `1..500`; `status_code` is
 * `100..599`.
 *
 * Shapes:
 *  - list: `{items,total,page,page_size,tracking:{available}}` - the flag
 *    is beside `items`, a row has no `tracking` key; `redirects` and
 *    `last_redirect` of a row are lifetime figures, the same numbers as
 *    `stats.total_redirects` / `stats.last_accessed_at` of the link.
 *    `status` is the `link.list` enum (`status: not_in_enum` otherwise)
 *    and, as there, `all` / `deleted` need the write permission (`403
 *    not_authorized`, "permission denied");
 *  - summary: the row's keys plus `updated_at` and `tracking`, with
 *    `redirects` counted inside the requested range (`last_redirect`
 *    stays lifetime);
 *  - time series: `{buckets:[{bucket_start,count}]}`, epoch seconds,
 *    zero-filled over the range by the server;
 *  - referrers: `{items:[{referrer,count}],total,page,page_size,
 *    truncated}`, most frequent first, then by referrer. The server
 *    reduces every referrer to its ORIGIN before it groups -
 *    `scheme://host[:port]`, scheme and host lower-cased; no credentials,
 *    path, query string or fragment - and keeps `http` / `https` only:
 *    anything else (a scheme-less token, `android-app://...`,
 *    `about:blank`) is `""`, the same as no referrer. Referrers that
 *    differ by path only are therefore ONE row. The console renders the
 *    value as it is and reduces nothing itself; {@link referrerOrigin} is
 *    this mock playing the server;
 *  - visitors: `{items,total,page,page_size,tracking:{available}}`, empty
 *    with `available: false` until tracking is collected. NOT part of the
 *    2026-12-02 reconciliation any more: Task 05.0 made the route
 *    Admin-only (`403 not_authorized` for a read-only session) and
 *    renamed the item's identifier to the surrogate `visitor_id`; this
 *    part follows the amended spec until the backend lands;
 *  - events: `{items,total,page,page_size}`, newest first, each item
 *    exactly `event_id, occurred_at (epoch seconds), status_code, domain,
 *    referrer, user_agent`; `referrer` is reduced the same way.
 *
 * `seedReferrers` / `seedEvents` apply that reduction, as the server would
 * to what it received. The `...Verbatim` variants bypass it: they exist
 * for the defensive tests only (a hostile value must still render as inert
 * text should a server ever send one).
 *
 * A soft-deleted link is served by the `{slug}` routes like any other
 * (as `link.get` does), to read-only sessions too.
 *
 * `created_at` / `updated_at` / `last_redirect` are RFC 3339 strings.
 */

const MAX_EPOCH = 4_000_000_000;
const MAX_SPAN = 366 * 86_400;
const HOUR = 3600;

function invalid(message: string): Response {
  return apiErrorResponse(400, 'invalid_request', message);
}

const HTTP_REFERRER = /^(https?):\/\/([^/?#\\]*)/i;

/**
 * The server's referrer reduction, for the mock: the origin of an `http` /
 * `https` referrer, or `''`.
 *
 * @param raw A `Referer` value as a client sent it.
 * @returns `scheme://host[:port]` with scheme and host lower-cased and
 *   credentials, path, query string and fragment removed; `''` for any
 *   other scheme, a scheme-less value or an empty host. The port is kept
 *   as written.
 */
export function referrerOrigin(raw: string): string {
  const match = HTTP_REFERRER.exec(raw.trim());
  if (match === null) {
    return '';
  }
  const [, scheme = '', authority = ''] = match;
  // Credentials end at the last `@` of the authority.
  const host = authority.slice(authority.lastIndexOf('@') + 1).toLowerCase();
  if (host === '' || host.startsWith(':') || /[\s<>"']/.test(host)) {
    return '';
  }
  return `${scheme.toLowerCase()}://${host}`;
}

/**
 * Groups referrer rows the way the server does after reducing them.
 *
 * @param rows Rows with any referrer text.
 * @returns One row per origin with the counts added up, most frequent
 *   first, then by referrer (`''` sorts first).
 */
function groupReferrers(rows: readonly ReferrerRow[]): ReferrerRow[] {
  const counts = new Map<string, number>();
  for (const row of rows) {
    const origin = referrerOrigin(row.referrer);
    counts.set(origin, (counts.get(origin) ?? 0) + row.count);
  }
  return [...counts.entries()]
    .map(([referrer, count]) => ({ referrer, count }))
    .sort(
      (left, right) =>
        right.count - left.count ||
        (left.referrer < right.referrer
          ? -1
          : Number(left.referrer > right.referrer)),
    );
}

/** Fixed "now" of the fixtures: events lie in the hours before it. */
export const FIXTURE_NOW_SECONDS = Math.floor(Date.now() / 1000);

/**
 * Builds the default events of a link: `count` events, one per ten
 * minutes going back from now, alternating `302` and `404`.
 */
export function makeEvents(count: number): LinkEventRow[] {
  return Array.from({ length: count }, (_, index) => ({
    event_id: `evt_${String(index + 1).padStart(4, '0')}`,
    // Epoch seconds, as the listener sends them.
    occurred_at: FIXTURE_NOW_SECONDS - (index + 1) * 600,
    status_code: index % 4 === 3 ? 404 : 302,
    domain: 'sho.rt',
    referrer: index % 2 === 0 ? 'https://news.example' : '',
    user_agent: `TestAgent/${String(index % 3)}`,
  }));
}

interface LinkAnalyticsState {
  tracking: boolean;
  events: LinkEventRow[];
  referrers: ReferrerRow[];
  referrersTruncated: boolean;
  visitors: LinkVisitorRow[];
  summary: Partial<LinkSummary>;
}

function initialState(): LinkAnalyticsState {
  return {
    tracking: false,
    events: makeEvents(60),
    referrers: [
      { referrer: 'https://news.example', count: 30 },
      { referrer: '', count: 20 },
      { referrer: 'https://social.example', count: 10 },
    ],
    referrersTruncated: false,
    visitors: [],
    summary: {},
  };
}

let state = initialState();

/** Test-facing controls of the per-link analytics mock. */
export const mockLinkAnalytics = {
  /** Restores the defaults; called after each test. */
  reset(): void {
    state = initialState();
  },
  /**
   * Sets the `tracking.available` the list, the summary and the visitor
   * list state (`false` by default, as on a server that collects no
   * tracking data yet).
   */
  setTracking(available: boolean): void {
    state.tracking = available;
  },
  /** Makes the referrer list report `truncated: true` (or not). */
  setReferrersTruncated(truncated: boolean): void {
    state.referrersTruncated = truncated;
  },
  /**
   * Replaces the events every link reports. Each `referrer` is reduced to
   * its origin, as the server stores it.
   */
  seedEvents(events: readonly LinkEventRow[]): void {
    state.events = events.map((event) => ({
      ...event,
      referrer:
        event.referrer === null ? null : referrerOrigin(event.referrer),
    }));
  },
  /**
   * Replaces the events with rows served exactly as given - values the
   * real server never sends. For defensive rendering tests only.
   */
  seedEventsVerbatim(events: readonly LinkEventRow[]): void {
    state.events = [...events];
  },
  /**
   * Replaces the referrers every link reports, given as the referrers of
   * the traffic: each is reduced to its origin, rows that then coincide
   * are merged (counts added) and the list is put in the server's order.
   */
  seedReferrers(referrers: readonly ReferrerRow[]): void {
    state.referrers = groupReferrers(referrers);
  },
  /**
   * Replaces the referrers with rows served exactly as given - values the
   * real server never sends. For defensive rendering tests only.
   */
  seedReferrersVerbatim(referrers: readonly ReferrerRow[]): void {
    state.referrers = [...referrers];
  },
  /** Replaces the visitors every link reports (to an Admin session). */
  seedVisitors(visitors: readonly LinkVisitorRow[]): void {
    state.visitors = [...visitors];
  },
  /** Overrides fields of every summary / list row (e.g. tracking counts). */
  overrideSummary(fields: Partial<LinkSummary>): void {
    state.summary = fields;
  },
};

function toRow(pair: UrlPair): LinkAnalyticsRow {
  return {
    slug: pair.slug,
    url: pair.url,
    created_at: pair.created_at,
    redirects: pair.stats.total_redirects,
    unique_visitors: 0,
    unique_ips: 0,
    unique_fingerprints: 0,
    last_redirect: pair.stats.last_accessed_at,
    suspicious_pct: 0,
    status: pair.status,
    ...rowOverrides(),
  };
}

/** `overrideSummary` fields that belong on a row (never the flag). */
function rowOverrides(): Partial<LinkAnalyticsRow> {
  const fields: Partial<LinkSummary> = { ...state.summary };
  delete fields.tracking;
  delete fields.updated_at;
  // Identity always comes from the link itself.
  delete fields.slug;
  return fields;
}

function eventSeconds(event: LinkEventRow): number {
  return typeof event.occurred_at === 'number'
    ? event.occurred_at
    : Date.parse(event.occurred_at) / 1000;
}

type Query = Map<string, string>;

function parseQuery(
  request: Request,
  declared: readonly string[],
): Query | Response {
  const params: Query = new Map();
  for (const [name, value] of new URL(request.url).searchParams) {
    if (!declared.includes(name)) {
      return invalid(`unknown query parameter: ${name}`);
    }
    if (params.has(name)) {
      return invalid(`duplicate query parameter: ${name}`);
    }
    params.set(name, value);
  }
  return params;
}

function integer(raw: string | undefined): number | undefined {
  return raw !== undefined && /^\d{1,10}$/.test(raw) ? Number(raw) : undefined;
}

interface Range {
  from: number;
  to: number;
}

/** The validated range, `null` when none was sent, or the `400`. */
function parseRange(query: Query): Range | null | Response {
  const rawFrom = query.get('from');
  const rawTo = query.get('to');
  if (rawFrom === undefined && rawTo === undefined) {
    return null;
  }
  const from = integer(rawFrom);
  const to = integer(rawTo);
  if (from === undefined || to === undefined) {
    return invalid('from and to must be supplied together');
  }
  if (from > MAX_EPOCH || to > MAX_EPOCH) {
    return invalid('invalid time range');
  }
  if (from > to) {
    return invalid('from must not be after to');
  }
  if (to - from > MAX_SPAN) {
    return invalid('range must not exceed 366 days');
  }
  return { from, to };
}

interface Paging {
  page: number;
  pageSize: number;
}

function parsePaging(query: Query): Paging | Response {
  const page = query.has('page') ? integer(query.get('page')) : 1;
  const pageSize = query.has('page_size')
    ? integer(query.get('page_size'))
    : 50;
  if (page === undefined || page < 1) {
    return invalid('page must be an integer >= 1');
  }
  if (pageSize === undefined || pageSize < 1) {
    return invalid('page_size must be an integer >= 1');
  }
  return { page, pageSize: Math.min(pageSize, 500) };
}

function pageOf<T>(
  items: readonly T[],
  paging: Paging,
  extras: Record<string, unknown> = {},
): Response {
  const first = (paging.page - 1) * paging.pageSize;
  return HttpResponse.json({
    items: items.slice(first, first + paging.pageSize),
    total: items.length,
    page: paging.page,
    page_size: paging.pageSize,
    ...extras,
  });
}

function trackingExtra(): Record<string, unknown> {
  return { tracking: { available: state.tracking } };
}

/** Session, budget and slug checks shared by the `{slug}` routes. */
function admit(request: Request, slug: string): UrlPair | Response {
  const rejection = rejectUnlessAuthorized(request) ?? rejectIfRateLimited();
  if (rejection !== null) {
    return rejection;
  }
  if (!MOCK_SLUG_PATTERN.test(slug)) {
    return invalid('invalid slug');
  }
  return (
    mockUrlPairs.all.find((pair) => pair.slug === slug) ??
    apiErrorResponse(404, 'not_found', 'link not found')
  );
}

const LIST_STATUSES = ['all', 'active', 'disabled', 'expired', 'deleted'];

const LIST_PARAMS = [
  'page',
  'page_size',
  'sort_by',
  'sort_direction',
  'q',
  'short_code',
  'target_domain',
  'status',
  'tag',
  'campaign',
  'from',
  'to',
];

/** `GET /analytics/links` -> `analytics.links`. */
export function linkAnalyticsListResponse(request: Request): Response {
  const rejection = rejectUnlessAuthorized(request) ?? rejectIfRateLimited();
  if (rejection !== null) {
    return rejection;
  }
  const query = parseQuery(request, LIST_PARAMS);
  if (query instanceof Response) {
    return query;
  }
  const range = parseRange(query);
  if (range instanceof Response) {
    return range;
  }
  const paging = parsePaging(query);
  if (paging instanceof Response) {
    return paging;
  }
  const sortBy = query.get('sort_by') ?? 'created_at';
  if (sortBy !== 'created_at' && sortBy !== 'slug' && sortBy !== 'updated_at') {
    return invalid('invalid sort_by');
  }
  const descending = (query.get('sort_direction') ?? 'desc') === 'desc';
  const status = query.get('status') ?? 'active';
  if (!LIST_STATUSES.includes(status)) {
    return invalid('status: not_in_enum');
  }
  // Same rule as `GET /url-pairs`: these two views need the write
  // permission.
  if (
    (status === 'all' || status === 'deleted') &&
    mockBackend.session?.permissions.includes('url_pairs:write') !== true
  ) {
    return apiErrorResponse(403, 'not_authorized', 'permission denied');
  }
  const searches = ['q', 'short_code', 'target_domain'].filter((name) =>
    query.has(name),
  );
  if (searches.length > 1) {
    return invalid('q has mutually exclusive filter sources');
  }
  const q = (
    query.get('q') ??
    query.get('short_code') ??
    query.get('target_domain') ??
    ''
  ).toLowerCase();
  const tag = query.get('tag');
  const campaign = query.get('campaign');
  const rows = mockUrlPairs.all
    .filter(
      (pair) =>
        (status === 'all' || pair.status === status) &&
        (q === '' ||
          pair.slug.toLowerCase().includes(q) ||
          pair.url.toLowerCase().includes(q)) &&
        (tag === undefined || pair.tags.includes(tag)) &&
        (campaign === undefined || pair.campaign?.name === campaign),
    )
    .sort((left, right) => {
      const order = left[sortBy].localeCompare(right[sortBy]);
      return descending ? -order : order;
    })
    .map(toRow);
  // The flag is stated once, beside `items`.
  return pageOf(rows, paging, trackingExtra());
}

/** `GET /analytics/links/{slug}` -> `analytics.link`. */
export function linkSummaryResponse(request: Request, slug: string): Response {
  const pair = admit(request, slug);
  if (pair instanceof Response) {
    return pair;
  }
  const query = parseQuery(request, ['from', 'to']);
  if (query instanceof Response) {
    return query;
  }
  const range = parseRange(query);
  if (range instanceof Response) {
    return range;
  }
  const summary: LinkSummary = {
    ...toRow(pair),
    // Counted inside the requested range; the list's figure is lifetime.
    redirects: state.events.filter(
      (event) =>
        range === null ||
        (eventSeconds(event) >= range.from && eventSeconds(event) <= range.to),
    ).length,
    updated_at: pair.updated_at,
    tracking: { available: state.tracking },
    ...(state.summary.redirects === undefined
      ? {}
      : { redirects: state.summary.redirects }),
  };
  return HttpResponse.json(summary);
}

/** `GET .../{slug}/timeseries` -> `analytics.link_timeseries`. */
export function linkTimeseriesResponse(
  request: Request,
  slug: string,
): Response {
  const pair = admit(request, slug);
  if (pair instanceof Response) {
    return pair;
  }
  const query = parseQuery(request, ['from', 'to', 'bucket']);
  if (query instanceof Response) {
    return query;
  }
  const range = parseRange(query);
  if (range instanceof Response) {
    return range;
  }
  const bucket = query.get('bucket') ?? 'day';
  if (bucket !== 'hour' && bucket !== 'day' && bucket !== 'week') {
    return invalid('bucket must be hour, day or week');
  }
  const step = { hour: HOUR, day: 24 * HOUR, week: 7 * 24 * HOUR }[bucket];
  const to = range?.to ?? FIXTURE_NOW_SECONDS;
  const from = range?.from ?? to - 24 * HOUR;
  const counts = new Map<number, number>();
  // Zero-filled by the server: one entry per bucket of the range.
  for (
    let start = Math.floor(from / step) * step;
    start <= to;
    start += step
  ) {
    counts.set(start, 0);
  }
  for (const event of state.events) {
    const at = eventSeconds(event);
    if (at >= from && at <= to) {
      const start = Math.floor(at / step) * step;
      counts.set(start, (counts.get(start) ?? 0) + 1);
    }
  }
  return HttpResponse.json({
    buckets: [...counts.entries()]
      .sort(([left], [right]) => left - right)
      .map(([start, count]) => ({ bucket_start: start, count })),
  });
}

/** `GET .../{slug}/referrers` -> `analytics.link_referrers`. */
export function linkReferrersResponse(
  request: Request,
  slug: string,
): Response {
  const pair = admit(request, slug);
  if (pair instanceof Response) {
    return pair;
  }
  const query = parseQuery(request, ['from', 'to', 'page', 'page_size']);
  if (query instanceof Response) {
    return query;
  }
  const range = parseRange(query);
  if (range instanceof Response) {
    return range;
  }
  const paging = parsePaging(query);
  return paging instanceof Response
    ? paging
    : pageOf(state.referrers, paging, {
        truncated: state.referrersTruncated,
      });
}

/**
 * `GET .../{slug}/visitors` -> `analytics.link_visitors` (no time range).
 *
 * Admin-only since Task 05.0 (built from the amended spec, not yet
 * reconciled): the command requires the registry `write` permission, so a
 * read-only session gets `403 not_authorized` once the request is
 * well-formed - before the link is looked up.
 */
export function linkVisitorsResponse(
  request: Request,
  slug: string,
): Response {
  const rejection = rejectUnlessAuthorized(request) ?? rejectIfRateLimited();
  if (rejection !== null) {
    return rejection;
  }
  if (!MOCK_SLUG_PATTERN.test(slug)) {
    return invalid('invalid slug');
  }
  const query = parseQuery(request, ['page', 'page_size']);
  if (query instanceof Response) {
    return query;
  }
  if (mockBackend.session?.role !== 'admin') {
    return apiErrorResponse(403, 'not_authorized', 'permission denied');
  }
  if (!mockUrlPairs.all.some((pair) => pair.slug === slug)) {
    return apiErrorResponse(404, 'not_found', 'link not found');
  }
  const paging = parsePaging(query);
  return paging instanceof Response
    ? paging
    : pageOf(state.visitors, paging, trackingExtra());
}

/**
 * `GET .../{slug}/events` -> `analytics.link_events`: newest first, no
 * sort parameter, exactly six keys per item (no `client_id_hash`).
 */
export function linkEventsResponse(request: Request, slug: string): Response {
  const pair = admit(request, slug);
  if (pair instanceof Response) {
    return pair;
  }
  const query = parseQuery(request, [
    'from',
    'to',
    'status_code',
    'page',
    'page_size',
  ]);
  if (query instanceof Response) {
    return query;
  }
  const range = parseRange(query);
  if (range instanceof Response) {
    return range;
  }
  const paging = parsePaging(query);
  if (paging instanceof Response) {
    return paging;
  }
  let status: number | undefined;
  if (query.has('status_code')) {
    status = integer(query.get('status_code'));
    if (status === undefined || status < 100 || status > 599) {
      // The listener's whole message for a value outside 100..599.
      return invalid('range');
    }
  }
  const matching = state.events.filter(
    (event) => status === undefined || event.status_code === status,
  );
  return pageOf(matching, paging);
}
