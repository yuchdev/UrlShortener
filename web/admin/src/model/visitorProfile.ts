import { isIdentityId } from './identityId';
import type { ServerTime } from './linkAnalytics';
import type { PaginationConfig } from './pagination';

/**
 * Visitor profiles (`visitor.list` / `visitor.get`; Task 05.0 backend spec
 * 01). Reconciled against the real listener in Task 05.0/05
 * (`e2e/contract.spec.ts` pins the routes; the key sets of
 * populated rows are the backend tests', mirrored by `identity.test.ts`).
 */

/** Keys of a `VisitorProfileView`, exactly as the spec lists them. */
export const VISITOR_PROFILE_KEYS = [
  'id',
  'primary_fingerprint_id',
  'first_seen_at',
  'last_seen_at',
  'redirect_count',
  'known_fingerprint_count',
  'known_ip_count',
  'regeneration_attempt_count',
  'current_risk_score',
  'current_risk_level',
] as const;

/** One visitor profile. Every identifier is an opaque surrogate id. */
export interface VisitorProfileView {
  /** Surrogate id of the profile. */
  id: string;
  /** Surrogate id of its primary fingerprint; absent when it has none. */
  primary_fingerprint_id?: string;
  /** First time seen. */
  first_seen_at: ServerTime;
  /** Latest time seen. */
  last_seen_at: ServerTime;
  /** Redirects attributed to the profile. */
  redirect_count: number;
  /** Distinct fingerprints seen for it. */
  known_fingerprint_count: number;
  /** Distinct coarse networks seen for it. */
  known_ip_count: number;
  /** Fingerprint regeneration attempts. */
  regeneration_attempt_count: number;
  /** Stored risk score (`0` until the tracking pipeline writes one). */
  current_risk_score: number;
  /** `low|medium|high|critical`, as sent. */
  current_risk_level: string;
}

/** Totals of the related lists, sent with a single profile. */
export interface VisitorRelatedTotals {
  /** Rows of `.../fingerprints`. */
  fingerprints_total: number;
  /** Rows of `.../ips`. */
  ips_total: number;
  /** Rows of `.../events`. */
  events_total: number;
}

/** `GET /visitor-profiles/{id}`: the view plus the related totals. */
export interface VisitorProfileDetail extends VisitorProfileView {
  /** Sizes of the related lists. */
  related: VisitorRelatedTotals;
}

/** `sort_by` allowlist of `GET /visitor-profiles`. */
export const VISITOR_PROFILE_SORT_FIELDS = [
  'last_seen_at',
  'first_seen_at',
  'redirect_count',
  'current_risk_score',
] as const;

/** A sort field of the visitor list. */
export type VisitorProfileSortField =
  (typeof VISITOR_PROFILE_SORT_FIELDS)[number];

/** Pagination of the visitor list (server default: `last_seen_at desc`). */
export const VISITOR_PROFILE_PAGINATION = {
  sortFields: VISITOR_PROFILE_SORT_FIELDS,
  defaultSortBy: 'last_seen_at',
  defaultSortDirection: 'desc',
} as const satisfies PaginationConfig<VisitorProfileSortField>;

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
 * Structural check of a received visitor profile; runs in every build.
 *
 * @param body The parsed JSON body, of any shape.
 * @returns `true` when the rendered fields have the right types, both ids
 *   follow the surrogate grammar and `related` holds its three totals.
 *   Never throws.
 */
export function isVisitorProfileDetail(
  body: unknown,
): body is VisitorProfileDetail {
  if (!isRecord(body) || !isRecord(body.related)) {
    return false;
  }
  const { related, primary_fingerprint_id: primary } = body;
  return (
    isIdentityId(body.id) &&
    (primary === undefined || isIdentityId(primary)) &&
    isServerTime(body.first_seen_at) &&
    isServerTime(body.last_seen_at) &&
    isCount(body.redirect_count) &&
    isCount(body.known_fingerprint_count) &&
    isCount(body.known_ip_count) &&
    isCount(body.regeneration_attempt_count) &&
    typeof body.current_risk_score === 'number' &&
    Number.isFinite(body.current_risk_score) &&
    typeof body.current_risk_level === 'string' &&
    isCount(related.fingerprints_total) &&
    isCount(related.ips_total) &&
    isCount(related.events_total)
  );
}
