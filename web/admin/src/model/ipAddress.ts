import { isIdentityId } from './identityId';
import type { ServerTime } from './linkAnalytics';
import type { PaginationConfig } from './pagination';

/**
 * Coarse IP networks (`ip.list` / `ip.get`; Task 05.0 backend spec 02).
 * Reconciled against the real listener in Task 05.0/05
 * (`e2e/contract.spec.ts` pins the routes; the key sets of
 * populated rows are the backend tests', mirrored by `identity.test.ts`).
 *
 * The server stores and sends a coarse network only (IPv4 `/24`, IPv6
 * `/48`): there is no full address anywhere, for any role, and the console
 * has nothing to widen it with.
 */

/** Keys of an `IpView`, exactly as the spec lists them. */
export const IP_KEYS = [
  'id',
  'ip_coarse',
  'first_seen_at',
  'last_seen_at',
  'redirect_count',
  'current_risk_score',
  'current_risk_level',
] as const;

/** One coarse network. */
export interface IpView {
  /** Surrogate id of the record. */
  id: string;
  /** The coarse network, e.g. `203.0.113.0/24`. Never a full address. */
  ip_coarse: string;
  /** First time seen. */
  first_seen_at: ServerTime;
  /** Latest time seen. */
  last_seen_at: ServerTime;
  /** Redirects attributed to the network. */
  redirect_count: number;
  /** Stored risk score (`0` until the tracking pipeline writes one). */
  current_risk_score: number;
  /** `low|medium|high|critical`, as sent. */
  current_risk_level: string;
}

/** `sort_by` allowlist of `GET /ips`. */
export const IP_SORT_FIELDS = [
  'last_seen_at',
  'first_seen_at',
  'redirect_count',
  'current_risk_score',
] as const;

/** A sort field of the IP list. */
export type IpSortField = (typeof IP_SORT_FIELDS)[number];

/** Pagination of the IP list (server default: `last_seen_at desc`). */
export const IP_PAGINATION = {
  sortFields: IP_SORT_FIELDS,
  defaultSortBy: 'last_seen_at',
  defaultSortDirection: 'desc',
} as const satisfies PaginationConfig<IpSortField>;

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
 * Structural check of a received IP record; runs in every build.
 *
 * @param body The parsed JSON body, of any shape.
 * @returns `true` when the rendered fields have the right types and the id
 *   follows the surrogate grammar. Never throws.
 */
export function isIpView(body: unknown): body is IpView {
  return (
    isRecord(body) &&
    isIdentityId(body.id) &&
    typeof body.ip_coarse === 'string' &&
    isServerTime(body.first_seen_at) &&
    isServerTime(body.last_seen_at) &&
    isCount(body.redirect_count) &&
    typeof body.current_risk_score === 'number' &&
    Number.isFinite(body.current_risk_score) &&
    typeof body.current_risk_level === 'string'
  );
}
