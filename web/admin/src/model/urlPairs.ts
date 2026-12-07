import type { FilterField, LinkStatusFilter } from './filters';
import {
  LINK_SORT_FIELDS,
  type LinkSortField,
  type PaginationConfig,
} from './pagination';

/**
 * URL pair (short link) as the admin API returns it.
 *
 * This is the `LinkView` object of the `link.*` commands
 * (docs/commands/README.md §3.1), unchanged: `GET /admin/api/v1/url-pairs`
 * maps to `link.list` and its `items` are `LinkView`s. Lifecycle is encoded
 * in `status`; there is no `enabled` or `deleted_at` key. `expires_at` is
 * always present: an RFC 3339 UTC string, or `null` for a link that never
 * expires.
 *
 * The shape, the list's query rules and its error answers are pinned on
 * the real listener by `e2e/url-pairs-contract.spec.ts` and
 * `e2e/link-detail-contract.spec.ts`.
 */

/** Lifecycle states of a link (`resolveLinkStatus`). */
export const URL_PAIR_STATUSES = [
  'active',
  'disabled',
  'expired',
  'deleted',
] as const;

/** A lifecycle state of a link. */
export type UrlPairStatus = (typeof URL_PAIR_STATUSES)[number];

/** Per-link redirect counters carried by every list item. */
export interface UrlPairStats {
  /** Redirects served since creation. */
  total_redirects: number;
  /** Redirects in the last 24 hours. */
  redirects_24h: number;
  /** Redirects in the last 7 days. */
  redirects_7d: number;
  /** Time of the latest redirect; `null` when never accessed. */
  last_accessed_at: string | null;
}

/** Campaign attribution of a link; every field is optional. */
export interface UrlPairCampaign {
  name?: string;
  source?: string;
  medium?: string;
  term?: string;
  content?: string;
  id?: string;
}

/** One URL pair. */
export interface UrlPair {
  /** Opaque link id. */
  id: string;
  /** The short code; the console addresses links by it. */
  slug: string;
  /** Redirect target. Untrusted text: render it, never follow it. */
  url: string;
  /** The public short URL. */
  short_url: string;
  /**
   * Creation timestamp: ISO-8601 UTC with second precision,
   * e.g. `2026-12-02T00:35:47Z`.
   */
  created_at: string;
  /** Last-modification timestamp, same format as `created_at`. */
  updated_at: string;
  /** Lifecycle state. */
  status: UrlPairStatus;
  /** `temporary` or `permanent`. */
  redirect_type: string;
  /** Tags. */
  tags: string[];
  /** Free-form string metadata. */
  metadata: Record<string, string>;
  /** Campaign attribution, or `null`. */
  campaign: UrlPairCampaign | null;
  /**
   * Expiry (RFC 3339 UTC, e.g. `2027-01-31T00:00:00Z`), or `null` when
   * the link never expires. Always sent. A moment in the past goes with
   * `status: expired` (unless the link is disabled or deleted).
   */
  expires_at: string | null;
  /** Redirect counters. */
  stats: UrlPairStats;
}

/** Path of the list below `/admin/api/v1`. */
export const URL_PAIRS_PATH = '/url-pairs';

/** Pagination settings of the URL-pair list (plan.md C3). */
export const URL_PAIR_PAGINATION = {
  sortFields: LINK_SORT_FIELDS,
  defaultSortBy: 'created_at',
  defaultSortDirection: 'desc',
} as const satisfies PaginationConfig<LinkSortField>;

/**
 * Filters of the URL-pair list. On link lists `short_code` and
 * `target_domain` fold into `q` (plan.md C3) and the server accepts at
 * most one of the three, so only `q` is offered. The route refuses any
 * parameter it does not declare (`400 invalid_request`): the global time
 * range is never sent to it.
 */
export const URL_PAIR_FILTER_FIELDS = [
  'q',
  'status',
  'tag',
  'campaign',
] as const satisfies readonly FilterField[];

/** A filter of the URL-pair list. */
export type UrlPairFilterField = (typeof URL_PAIR_FILTER_FIELDS)[number];

/**
 * `status` values that list links a read-only role may not see: the
 * server answers `403 not_authorized` for them without `url_pairs:write`,
 * on the URL-pair list and on the link-analytics list alike.
 */
export const WRITE_ONLY_LINK_STATUSES: readonly LinkStatusFilter[] = [
  'all',
  'deleted',
];

const READ_STATUS_OPTIONS: readonly LinkStatusFilter[] = ['disabled', 'expired'];
const WRITE_STATUS_OPTIONS: readonly LinkStatusFilter[] = [
  'all',
  'disabled',
  'expired',
  'deleted',
];

/**
 * The `status` values a link list offers. `active` is the server default
 * and is offered as "no filter", so it is not in the list.
 *
 * @param canWrite Whether the viewer holds `url_pairs:write`.
 * @returns The options, in display order; `all` and `deleted` only with
 *   the write permission. A UI hint only: the server enforces it.
 */
export function linkStatusOptions(
  canWrite: boolean,
): readonly LinkStatusFilter[] {
  return canWrite ? WRITE_STATUS_OPTIONS : READ_STATUS_OPTIONS;
}

/**
 * Whether a requested `status` filter must be dropped for this viewer
 * (the list then shows its default, active links).
 *
 * @param status The requested value, if any.
 * @param canWrite Whether the viewer holds `url_pairs:write`.
 * @returns `true` for `all` / `deleted` without the write permission.
 */
export function isStatusRefusedForRole(
  status: LinkStatusFilter | undefined,
  canWrite: boolean,
): boolean {
  return (
    !canWrite && status !== undefined && WRITE_ONLY_LINK_STATUSES.includes(status)
  );
}

/**
 * Slug grammar (ADR 0004 §6): the server refuses anything else with
 * `400 invalid_request` before any lookup, so the console does not ask.
 */
export const SLUG_PATTERN = /^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$/;

/**
 * Checks a slug taken from the address bar or a row.
 *
 * @param value Any text.
 * @returns `true` when it matches {@link SLUG_PATTERN}.
 */
export function isValidSlug(value: string): boolean {
  return SLUG_PATTERN.test(value);
}

/**
 * API path of one URL pair.
 *
 * @param slug A slug; encoded as one path segment.
 * @returns The path below `/admin/api/v1`.
 */
export function urlPairPath(slug: string): string {
  return `${URL_PAIRS_PATH}/${encodeURIComponent(slug)}`;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isStringMap(value: unknown): value is Record<string, string> {
  return (
    isRecord(value) &&
    Object.values(value).every((entry) => typeof entry === 'string')
  );
}

/**
 * Structural check of a received `LinkView`; runs in every build so that a
 * malformed body is the `invalid_response` state, never a broken render.
 *
 * @param body The parsed JSON body, of any shape.
 * @returns `true` when the fields the console renders have the right
 *   types, `expires_at` (a string or `null`) included; a body without
 *   that key is refused. Unknown keys are tolerated. Never throws.
 */
export function isUrlPair(body: unknown): body is UrlPair {
  if (!isRecord(body) || !isRecord(body.stats)) {
    return false;
  }
  const { stats, campaign, expires_at: expiresAt } = body;
  return (
    typeof body.slug === 'string' &&
    typeof body.url === 'string' &&
    typeof body.short_url === 'string' &&
    typeof body.created_at === 'string' &&
    typeof body.updated_at === 'string' &&
    typeof body.status === 'string' &&
    typeof body.redirect_type === 'string' &&
    Array.isArray(body.tags) &&
    body.tags.every((tag) => typeof tag === 'string') &&
    isStringMap(body.metadata) &&
    (campaign === null ||
      (isRecord(campaign) &&
        Object.values(campaign).every(
          (entry) => entry === undefined || typeof entry === 'string',
        ))) &&
    typeof stats.total_redirects === 'number' &&
    (stats.last_accessed_at === null ||
      typeof stats.last_accessed_at === 'string') &&
    (expiresAt === null || typeof expiresAt === 'string')
  );
}

/**
 * What the enable / disable control offers for a link. `LinkView` has no
 * `enabled` key: `disabled` wins over `expired` in `status`, so every
 * status but `disabled` means the link is enabled; a deleted link offers
 * nothing (restore is not a console action).
 *
 * @param status The link's `status`, as sent.
 * @returns `'disable'`, `'enable'`, or `undefined` for no control.
 */
export function enabledActionFor(
  status: string,
): 'enable' | 'disable' | undefined {
  if (status === 'disabled') {
    return 'enable';
  }
  return status === 'active' || status === 'expired' ? 'disable' : undefined;
}
