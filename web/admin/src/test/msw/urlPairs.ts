import { HttpResponse } from 'msw';

import { LINK_SORT_FIELDS, type PageResponse } from '../../model/pagination';
import type { UrlPair, UrlPairStatus } from '../../model/urlPairs';
import {
  apiErrorResponse,
  mockBackend,
  rejectIfMutationRateLimited,
  rejectIfRateLimited,
  rejectUnlessAuthorized,
} from './mockBackend';

/**
 * Mock of `GET /admin/api/v1/url-pairs` (-> `link.list`), following the
 * ruled wire format (plan.md C3). Every rule below was captured from the
 * real admin listener (2026-12-02) and is pinned there by
 * `e2e/url-pairs-contract.spec.ts`; if that spec fails, this mock no longer
 * describes the backend.
 *
 *  - the query string is parsed strictly: an unknown name, a repeated name,
 *    an empty `&` segment or more than 32 parameters is `invalid_request`.
 *    Declared names: `page`, `page_size`, `sort_by`, `sort_direction` and
 *    the filters of this route (`status`, `tag`, `campaign`, `q`,
 *    `short_code`, `target_domain`); names are case-sensitive. Everything
 *    else is refused as unknown: the other shared filters
 *    (`visitor_profile_id`, `fingerprint_id`, `ip_id`, `referrer_domain`,
 *    `risk_level`) and the global time range (`from`, `to`, `bucket`,
 *    `timezone`);
 *  - one session has a request budget: over it the route answers
 *    `429 rate_limited` (after the session check, before parsing);
 *  - `page`: integer >= 1 (default 1). `page_size`: integer >= 1 (default
 *    50), a value above 500 is capped to 500, not refused. The envelope
 *    echoes the applied values. `(page - 1) * page_size` above 1,000,000 is
 *    `invalid_request`;
 *  - `sort_by` (`created_at`|`slug`|`updated_at`) + `sort_direction`
 *    (`asc`|`desc`), both or neither (default `created_at` `desc`);
 *  - `status` omitted = `active`; a value outside the enum (including an
 *    empty or upper-case one) is `invalid_request`; `all`/`deleted` need
 *    the write permission (`403 not_authorized`, "permission denied",
 *    otherwise);
 *  - `q`, `tag`, `campaign`: at most 128 UTF-8 bytes and no control bytes,
 *    else `invalid_request`. Values are not trimmed. `q` is a
 *    case-insensitive substring match on slug or target URL (an empty `q`
 *    is no filter); `tag` and `campaign` (campaign name) match exactly;
 *  - `short_code` (`[A-Za-z0-9_-]{1,64}`) and `target_domain` fold into
 *    `q`; at most one of `q` / `short_code` / `target_domain` may be given;
 *  - `target_domain` must be a hostname token, else `invalid_request`:
 *    labels of letters, digits and hyphens separated by single dots, each
 *    1-63 characters with no hyphen at either end, at most 253 characters
 *    in total; it is lower-cased before matching;
 *  - a page past the end is `200` with no items and the real `total`;
 *  - response: exactly `{items, total, page, page_size}`, items being
 *    `LinkView` objects with second-precision `...Z` timestamps; every
 *    item carries `expires_at` (an RFC 3339 UTC string or `null`).
 */

const BASE_SECONDS = Date.UTC(2026, 0, 1) / 1000;

function isoSeconds(seconds: number): string {
  return new Date(seconds * 1000).toISOString().replace('.000Z', 'Z');
}

/**
 * Builds one `LinkView` fixture.
 *
 * @param index Position in the data set; drives every derived field.
 * @param overrides Fields to replace.
 * @returns The fixture.
 */
export function makeUrlPair(
  index: number,
  overrides: Partial<UrlPair> = {},
): UrlPair {
  const slug = `link-${String(index).padStart(3, '0')}`;
  const created = BASE_SECONDS + index * 3600;
  return {
    id: `lnk_${String(index).padStart(6, '0')}`,
    slug,
    url: `https://example.com/landing/${String(index)}`,
    short_url: `https://sho.rt/${slug}`,
    created_at: isoSeconds(created),
    // Reversed against creation, so the two sort orders differ.
    updated_at: isoSeconds(BASE_SECONDS + (1000 - index) * 3600),
    // Always present on the wire: a string, or `null` for "never".
    expires_at: null,
    status: 'active',
    redirect_type: 'temporary',
    tags: index % 2 === 0 ? ['even'] : ['odd'],
    metadata: {},
    campaign: index % 10 === 0 ? { name: 'spring' } : null,
    stats: {
      total_redirects: index * 10,
      redirects_24h: index,
      redirects_7d: index * 3,
      last_accessed_at: index % 3 === 0 ? null : isoSeconds(created + 60),
    },
    ...overrides,
  };
}

/** Size of the default data set. */
export const DEFAULT_URL_PAIR_COUNT = 120;

function defaultPairs(): UrlPair[] {
  return Array.from({ length: DEFAULT_URL_PAIR_COUNT }, (_, offset) => {
    const index = offset + 1;
    let status: UrlPairStatus = 'active';
    // 5 disabled, 1 expired, 1 deleted; the other 113 are active.
    if (index === 119) {
      status = 'expired';
    } else if (index === 120) {
      status = 'deleted';
    } else if (index > 113) {
      status = 'disabled';
    }
    return makeUrlPair(
      index,
      // An expired link is one whose expiry lies in the past.
      status === 'expired'
        ? { status, expires_at: '2025-06-01T00:00:00Z' }
        : { status },
    );
  });
}

let pairs = defaultPairs();

/** One `PATCH /url-pairs/{slug}` the mock received. */
export interface RecordedPatch {
  /** The decoded path slug. */
  slug: string;
  /** The parsed JSON body. */
  body: unknown;
  /** HTTP status the mock answered with. */
  status: number;
}

let patches: RecordedPatch[] = [];
let patchGate: Promise<void> | null = null;

/** The URL-pair data set served by the default handler. */
export const mockUrlPairs = {
  /** Restores the default 120 links. */
  reset(): void {
    pairs = defaultPairs();
    patches = [];
    patchGate = null;
  },
  /** Every PATCH received, oldest first. */
  get patches(): readonly RecordedPatch[] {
    return patches;
  },
  /** Replaces one link in place (as another operator's edit would). */
  replace(slug: string, changes: Partial<UrlPair>): void {
    pairs = pairs.map((pair) =>
      pair.slug === slug ? { ...pair, ...changes } : pair,
    );
  },
  /**
   * Holds every PATCH answer back until the returned function is called,
   * so a test can look at the screen while a mutation is in flight.
   */
  holdPatches(): () => void {
    let release: () => void = () => undefined;
    patchGate = new Promise<void>((resolve) => {
      release = resolve;
    });
    return () => {
      patchGate = null;
      release();
    };
  },
  /** Replaces the data set. */
  seed(next: readonly UrlPair[]): void {
    pairs = [...next];
  },
  /** The current data set. */
  get all(): readonly UrlPair[] {
    return pairs;
  },
};

function invalid(message: string): Response {
  return apiErrorResponse(400, 'invalid_request', message);
}

/** The filters `GET /url-pairs` declares; any other one is refused. */
export const URL_PAIR_DECLARED_FILTERS = [
  'status',
  'tag',
  'campaign',
  'q',
  'short_code',
  'target_domain',
] as const;

const MAX_PARAMETERS = 32;
const MAX_PAGE_SIZE = 500;
const MAX_OFFSET = 1_000_000;
const MAX_TEXT_BYTES = 128;
const DECLARED_NAMES: readonly string[] = [
  'page',
  'page_size',
  'sort_by',
  'sort_direction',
  ...URL_PAIR_DECLARED_FILTERS,
];
const STATUS_VALUES = ['all', 'active', 'disabled', 'expired', 'deleted'];
const CODE_PATTERN = /^[A-Za-z0-9_-]{1,64}$/;
const TEXT_FIELDS = ['q', 'tag', 'campaign'] as const;
const CODE_FIELDS = ['short_code'] as const;
const MAX_HOST_LENGTH = 253;
const MAX_HOST_LABEL_LENGTH = 63;

/**
 * The server's hostname-token rule, written label by label (deliberately
 * not the model's pattern, so the two are checked against each other).
 */
function isHostnameToken(value: string): boolean {
  if (value.length < 1 || value.length > MAX_HOST_LENGTH) {
    return false;
  }
  return value
    .split('.')
    .every(
      (label) =>
        label.length >= 1 &&
        label.length <= MAX_HOST_LABEL_LENGTH &&
        /^[A-Za-z0-9-]+$/.test(label) &&
        !label.startsWith('-') &&
        !label.endsWith('-'),
    );
}

/** `undefined` for anything that is not a plain decimal integer >= 1. */
function parsePositive(raw: string): number | undefined {
  if (!/^\d{1,10}$/.test(raw)) {
    return undefined;
  }
  const value = Number(raw);
  return value >= 1 ? value : undefined;
}

function isMalformedText(value: string): boolean {
  const bytes = new TextEncoder().encode(value);
  return (
    bytes.length > MAX_TEXT_BYTES ||
    bytes.some((byte) => byte < 0x20 || byte === 0x7f)
  );
}

/**
 * Parses the raw query string as strictly as the real listener.
 *
 * @param search `URL.search`, with or without the leading `?`.
 * @returns The parameters, or the `invalid_request` answer.
 */
function parseStrictQuery(search: string): Map<string, string> | Response {
  const params = new Map<string, string>();
  const text = search.startsWith('?') ? search.slice(1) : search;
  if (text === '') {
    return params;
  }
  const segments = text.split('&');
  if (segments.some((segment) => segment === '')) {
    return invalid('malformed query string');
  }
  if (segments.length > MAX_PARAMETERS) {
    return invalid('too many query parameters');
  }
  for (const [name, value] of new URLSearchParams(text)) {
    if (!DECLARED_NAMES.includes(name)) {
      return invalid(`unknown query parameter: ${name}`);
    }
    if (params.has(name)) {
      return invalid(`duplicate query parameter: ${name}`);
    }
    params.set(name, value);
  }
  return params;
}

/**
 * Answers one list request from the current data set.
 *
 * @param request The intercepted request.
 * @returns The list envelope, or an error envelope (401/429/400/403).
 */
export function urlPairsResponse(request: Request): Response {
  const rejection = rejectUnlessAuthorized(request);
  if (rejection !== null) {
    return rejection;
  }
  const limited = rejectIfRateLimited();
  if (limited !== null) {
    return limited;
  }
  const params = parseStrictQuery(new URL(request.url).search);
  if (params instanceof Response) {
    return params;
  }

  const rawPage = params.get('page');
  const page = rawPage === undefined ? 1 : parsePositive(rawPage);
  if (page === undefined) {
    return invalid('page must be an integer >= 1');
  }
  const rawPageSize = params.get('page_size');
  const requestedSize =
    rawPageSize === undefined ? 50 : parsePositive(rawPageSize);
  if (requestedSize === undefined) {
    return invalid('page_size must be an integer >= 1');
  }
  // Capped, not refused.
  const pageSize = Math.min(requestedSize, MAX_PAGE_SIZE);
  if ((page - 1) * pageSize > MAX_OFFSET) {
    return invalid('page is out of range');
  }

  const sortBy = params.get('sort_by');
  const sortDirection = params.get('sort_direction');
  if ((sortBy === undefined) !== (sortDirection === undefined)) {
    return invalid('sort_by and sort_direction must be supplied together');
  }
  const sortField =
    sortBy === undefined
      ? 'created_at'
      : LINK_SORT_FIELDS.find((field) => field === sortBy);
  if (sortField === undefined) {
    return invalid('invalid sort_by');
  }
  if (
    sortDirection !== undefined &&
    sortDirection !== 'asc' &&
    sortDirection !== 'desc'
  ) {
    return invalid('sort_direction must be asc or desc');
  }
  const descending = (sortDirection ?? 'desc') === 'desc';

  for (const field of TEXT_FIELDS) {
    if (isMalformedText(params.get(field) ?? '')) {
      return invalid(`${field} is malformed`);
    }
  }
  for (const field of CODE_FIELDS) {
    const value = params.get(field);
    if (value !== undefined && !CODE_PATTERN.test(value)) {
      return invalid(`${field} is malformed`);
    }
  }
  const targetDomain = params.get('target_domain');
  if (targetDomain !== undefined && !isHostnameToken(targetDomain)) {
    return invalid('target_domain is malformed');
  }
  const searches = ['q', 'short_code', 'target_domain'].filter((name) =>
    params.has(name),
  );
  if (searches.length > 1) {
    return invalid('q has mutually exclusive filter sources');
  }

  const status = params.get('status') ?? 'active';
  if (!STATUS_VALUES.includes(status)) {
    return invalid('status: not_in_enum');
  }
  if (
    (status === 'all' || status === 'deleted') &&
    mockBackend.session?.permissions.includes('url_pairs:write') !== true
  ) {
    return apiErrorResponse(403, 'not_authorized', 'permission denied');
  }

  // `short_code` and `target_domain` fold into `q`; an empty `q` is no
  // filter.
  const folded = (
    params.get('q') ??
    params.get('short_code') ??
    params.get('target_domain') ??
    ''
  ).toLowerCase();
  const q = folded === '' ? undefined : folded;
  const tag = params.get('tag');
  const campaign = params.get('campaign');

  const matching = pairs
    .filter(
      (pair) =>
        (status === 'all' || pair.status === status) &&
        (q === undefined ||
          pair.slug.toLowerCase().includes(q) ||
          pair.url.toLowerCase().includes(q)) &&
        (tag === undefined || pair.tags.includes(tag)) &&
        (campaign === undefined || pair.campaign?.name === campaign),
    )
    .sort((left, right) => {
      const order = left[sortField].localeCompare(right[sortField]);
      return descending ? -order : order;
    });

  const first = (page - 1) * pageSize;
  const body: PageResponse<UrlPair> = {
    items: matching.slice(first, first + pageSize),
    total: matching.length,
    page,
    page_size: pageSize,
  };
  return HttpResponse.json(body);
}

/** The slug grammar the listener enforces before any dispatch. */
export const MOCK_SLUG_PATTERN = /^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$/;

/**
 * Answers `GET /url-pairs/{slug}` (-> `link.get`), as captured from the
 * real listener: `401` without a session, `429` over the read budget,
 * `400 invalid_request` for a slug outside the grammar ("invalid slug")
 * or any query parameter ("unknown query parameter: x"), `404 not_found`
 * ("Link not found") for an unknown slug, else the `LinkView`.
 */
export function urlPairDetailResponse(request: Request, slug: string): Response {
  const rejection = rejectUnlessAuthorized(request) ?? rejectIfRateLimited();
  if (rejection !== null) {
    return rejection;
  }
  if (!MOCK_SLUG_PATTERN.test(slug)) {
    return invalid('invalid slug');
  }
  const [unknown] = new URL(request.url).searchParams.keys();
  if (unknown !== undefined) {
    return invalid(`unknown query parameter: ${unknown}`);
  }
  const pair = pairs.find((entry) => entry.slug === slug);
  return pair === undefined
    ? apiErrorResponse(404, 'not_found', 'Link not found')
    : HttpResponse.json(pair);
}

const PATCH_FIELDS = ['enabled', 'expires_at', 'tags', 'metadata', 'campaign'];
const CAMPAIGN_KEYS = ['name', 'source', 'medium', 'term', 'content', 'id'];

function isPlainObject(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function bytes(text: string): number {
  return new TextEncoder().encode(text).length;
}

/** Largest PATCH body the listener reads, in bytes (16 KiB). */
export const MAX_PATCH_BODY_BYTES = 16 * 1024;

/**
 * `null` when the body is acceptable to `link.update`, else why not, in
 * the listener's words (`target_url: unknown`, `enabled: wrong_type`,
 * `tags violate constraints`, `expires_at: invalid_timestamp`).
 */
function patchProblem(body: Record<string, unknown>): string | null {
  for (const name of Object.keys(body)) {
    if (!PATCH_FIELDS.includes(name)) {
      return `${name}: unknown`;
    }
  }
  const { enabled, expires_at: expiresAt, tags, metadata, campaign } = body;
  if (enabled !== undefined && typeof enabled !== 'boolean') {
    return 'enabled: wrong_type';
  }
  if (
    expiresAt !== undefined &&
    expiresAt !== null &&
    (typeof expiresAt !== 'string' ||
      !/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(\.\d{1,9})?Z$/.test(
        expiresAt,
      ) ||
      Number.isNaN(Date.parse(expiresAt)))
  ) {
    // The listener's word for a number, a non-UTC or an impossible time.
    return 'expires_at: invalid_timestamp';
  }
  if (tags !== undefined) {
    if (!Array.isArray(tags)) {
      return 'tags: wrong_type';
    }
    if (
      tags.length > 20 ||
      !tags.every(
        (tag) =>
          typeof tag === 'string' &&
          /^[A-Za-z0-9:_-]{1,32}$/.test(tag),
      )
    ) {
      return 'tags violate constraints';
    }
  }
  if (metadata !== undefined) {
    if (
      !isPlainObject(metadata) ||
      Object.keys(metadata).length > 50 ||
      !Object.entries(metadata).every(
        ([key, value]) =>
          key !== '' &&
          bytes(key) <= 64 &&
          typeof value === 'string' &&
          bytes(value) <= 512,
      )
    ) {
      return 'metadata violates constraints';
    }
  }
  if (campaign !== undefined && campaign !== null) {
    if (
      !isPlainObject(campaign) ||
      !Object.entries(campaign).every(
        ([key, value]) =>
          CAMPAIGN_KEYS.includes(key) &&
          typeof value === 'string' &&
          bytes(value) <= 128,
      )
    ) {
      return 'campaign violates constraints';
    }
  }
  return null;
}

/**
 * Answers `PATCH /url-pairs/{slug}` (-> `link.update`), reconciled against
 * the real listener (2026-12-02):
 *
 *  1. session, JSON content type, CSRF: `401` / `415` / `403 csrf_failed`;
 *  2. the **mutation** budget - separate from the read budget - `429
 *     rate_limited` + `Retry-After`; a request refused in step 1 does not
 *     reach it;
 *  3. the transport's own checks, all `400 invalid_request`: the slug
 *     grammar ("invalid slug"), no query string ("query parameters are not
 *     accepted on this route"), a body of at most 16 KiB ("request body
 *     too large") that is a JSON object ("request body must be a JSON
 *     object") without a `slug` member, whatever its value ("body cannot
 *     override the path parameter");
 *  4. the command registry: the write permission (`403 not_authorized`,
 *     "permission denied"), then the fields - only `enabled`,
 *     `expires_at`, `tags`, `metadata`, `campaign` (`target_url: unknown`,
 *     `enabled: wrong_type`, `tags violate constraints`), then the link:
 *     `404 not_found` ("Link not found") for an unknown slug and `409
 *     slug_conflict` ("slug belongs to a deleted link; restore it first")
 *     for a soft-deleted one, whatever the body - `{}` included.
 *
 * On success the answer is the updated `LinkView`: `enabled` moves
 * `status` between `active` and `disabled`, `expires_at` is stored as sent
 * (a moment in the past is accepted and makes the status `expired`,
 * `null` removes the expiry), `updated_at` advances. The redirect
 * statistics (`stats`) are never changed by a PATCH.
 */
export async function urlPairPatchResponse(
  request: Request,
  slug: string,
): Promise<Response> {
  const body: unknown = await request
    .clone()
    .json()
    .catch(() => undefined);
  const answer = (response: Response): Response => {
    patches.push({ slug, body, status: response.status });
    return response;
  };
  if (patchGate !== null) {
    await patchGate;
  }
  const rejection =
    rejectUnlessAuthorized(request) ?? rejectIfMutationRateLimited();
  if (rejection !== null) {
    return answer(rejection);
  }
  if (!MOCK_SLUG_PATTERN.test(slug)) {
    return answer(invalid('invalid slug'));
  }
  if (new URL(request.url).search !== '') {
    return answer(invalid('query parameters are not accepted on this route'));
  }
  const raw = await request.clone().text();
  if (bytes(raw) > MAX_PATCH_BODY_BYTES) {
    return answer(invalid('request body too large'));
  }
  if (!isPlainObject(body)) {
    return answer(invalid('request body must be a JSON object'));
  }
  if ('slug' in body) {
    return answer(invalid('body cannot override the path parameter'));
  }
  if (mockBackend.session?.permissions.includes('url_pairs:write') !== true) {
    return answer(apiErrorResponse(403, 'not_authorized', 'permission denied'));
  }
  const problem = patchProblem(body);
  if (problem !== null) {
    return answer(invalid(problem));
  }
  const current = pairs.find((entry) => entry.slug === slug);
  if (current === undefined) {
    return answer(apiErrorResponse(404, 'not_found', 'Link not found'));
  }
  if (current.status === 'deleted') {
    return answer(
      apiErrorResponse(
        409,
        'slug_conflict',
        'slug belongs to a deleted link; restore it first',
      ),
    );
  }
  const next: UrlPair = {
    ...current,
    updated_at: isoSeconds(Date.parse(current.updated_at) / 1000 + 1),
  };
  if (typeof body.enabled === 'boolean') {
    next.status = body.enabled ? 'active' : 'disabled';
  }
  if (Array.isArray(body.tags)) {
    next.tags = body.tags as string[];
  }
  if (isPlainObject(body.metadata)) {
    next.metadata = body.metadata as Record<string, string>;
  }
  if (body.campaign !== undefined) {
    next.campaign = body.campaign as UrlPair['campaign'];
  }
  if (body.expires_at !== undefined) {
    const expiry = body.expires_at as string | null;
    next.expires_at = expiry;
    if (next.status !== 'disabled') {
      next.status =
        expiry !== null && Date.parse(expiry) <= Date.now()
          ? 'expired'
          : 'active';
    }
  }
  mockUrlPairs.replace(slug, next);
  return answer(HttpResponse.json(next));
}
