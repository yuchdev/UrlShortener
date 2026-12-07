import { RISK_LEVELS, type RiskLevel } from './filters';
import {
  FINGERPRINT_PROVIDERS,
  type FingerprintProvider,
} from './fingerprint';
import { isIdentityId } from './identityId';
import type { ServerTime } from './linkAnalytics';
import type { PaginationConfig } from './pagination';
import { parseEnumParam, type SearchParamsCodec } from './searchParams';

/**
 * What the three halves of the identity explorer (visitor profiles,
 * fingerprints, coarse IP networks) share: the route table, the related
 * lists and their item shapes, the enumerated filters and the URL state of
 * a detail page (Task 05.0, ADR 0004 §6/§7 as amended 2026-12-03).
 *
 * The explorer is Admin-only and every read of it is audited and counted
 * against a small per-session budget on the server, so the console asks
 * only for what the operator explicitly opens.
 */

/** The three kinds of identity record. */
export const IDENTITY_KINDS = ['visitor', 'fingerprint', 'ip'] as const;

/** A kind of identity record. */
export type IdentityKind = (typeof IDENTITY_KINDS)[number];

/** API collection path of each kind, below `/admin/api/v1`. */
export const IDENTITY_API_PATHS: Readonly<Record<IdentityKind, string>> = {
  visitor: '/visitor-profiles',
  fingerprint: '/fingerprints',
  ip: '/ips',
};

/** First element of every query key of each kind. */
export const IDENTITY_QUERY_SCOPES: Readonly<Record<IdentityKind, string>> = {
  visitor: 'visitorProfiles',
  fingerprint: 'fingerprints',
  ip: 'ips',
};

/** Every related list any kind has. */
export const IDENTITY_RELATIONS = [
  'events',
  'fingerprints',
  'ips',
  'visitors',
  'regenerations',
] as const;

/** A related list. */
export type IdentityRelation = (typeof IDENTITY_RELATIONS)[number];

/**
 * The related lists of each kind: one declared route per entry
 * (`/{collection}/{id}/{relation}`), in the order the page shows them.
 */
export const RELATIONS_BY_KIND = {
  visitor: ['fingerprints', 'ips', 'events'],
  fingerprint: ['events', 'ips', 'regenerations'],
  ip: ['events', 'fingerprints', 'visitors'],
} as const satisfies Readonly<Record<IdentityKind, readonly IdentityRelation[]>>;

/** Section titles of the related lists. */
export const RELATION_LABELS: Readonly<Record<IdentityRelation, string>> = {
  events: 'Events',
  fingerprints: 'Fingerprints',
  ips: 'IP networks',
  visitors: 'Visitor profiles',
  regenerations: 'Fingerprint regenerations',
};

/** The related lists as they read inside a sentence ("No ... to show"). */
export const RELATION_NOUNS: Readonly<Record<IdentityRelation, string>> = {
  events: 'events',
  fingerprints: 'fingerprints',
  ips: 'IP networks',
  visitors: 'visitor profiles',
  regenerations: 'fingerprint regenerations',
};

/**
 * API path of an identity read.
 *
 * @param kind The collection.
 * @param id A surrogate id, or omitted for the list.
 * @param relation A related list of that record.
 * @returns The path below `/admin/api/v1`; the id is encoded as one path
 *   segment.
 * @throws Error when `id` is not a surrogate id: a caller must have
 *   validated it, and no request may be built from anything else.
 */
export function identityApiPath(
  kind: IdentityKind,
  id?: string,
  relation?: IdentityRelation,
): string {
  const base = IDENTITY_API_PATHS[kind];
  if (id === undefined) {
    return base;
  }
  if (!isIdentityId(id)) {
    throw new Error('identityApiPath: not a surrogate id');
  }
  const record = `${base}/${encodeURIComponent(id)}`;
  return relation === undefined ? record : `${record}/${relation}`;
}

/** An event of a related `events` list: exactly these keys. */
export interface IdentityEventItem {
  /** When the redirect happened. */
  occurred_at: ServerTime;
  /** Short code of the link. */
  slug: string;
  /** `low|medium|high|critical`, as sent. */
  risk_level: string;
  /**
   * Origin of the referrer (`scheme://host[:port]`), reduced by the
   * server. Always sent; the empty string means direct traffic.
   * Untrusted text.
   */
  referrer: string;
}

/** A row of a related `fingerprints` list. */
export interface RelatedFingerprintItem {
  /** Surrogate id of the fingerprint. */
  id: string;
  /** Provider name. Shown as text. */
  provider: string;
  /** Provider confidence, as stored. */
  confidence: number;
  /** Latest time seen. */
  last_seen_at: ServerTime;
  /** `low|medium|high|critical`, as sent. */
  current_risk_level: string;
}

/** A row of a related `ips` list. */
export interface RelatedIpItem {
  /** Surrogate id of the record. */
  id: string;
  /** The coarse network. Never a full address. */
  ip_coarse: string;
  /** Latest time seen. */
  last_seen_at: ServerTime;
  /** `low|medium|high|critical`, as sent. */
  current_risk_level: string;
}

/** A row of a related `visitors` list. */
export interface RelatedVisitorItem {
  /** Surrogate id of the profile. */
  id: string;
  /** Latest time seen. */
  last_seen_at: ServerTime;
  /** Redirects attributed to the profile. */
  redirect_count: number;
  /** `low|medium|high|critical`, as sent. */
  current_risk_level: string;
}

/**
 * A row of a related `regenerations` list: the time alone. The list hangs
 * off one fingerprint (`/fingerprints/{id}/regenerations`), so a row
 * carries no identifier of its own.
 */
export interface RegenerationItem {
  /** When the fingerprint was regenerated. */
  occurred_at: ServerTime;
}

/** Item type of each related list. */
export interface RelatedItemMap {
  events: IdentityEventItem;
  fingerprints: RelatedFingerprintItem;
  ips: RelatedIpItem;
  visitors: RelatedVisitorItem;
  regenerations: RegenerationItem;
}

const RELATION_PREFIXES: Readonly<Record<IdentityRelation, string>> = {
  events: 'ev_',
  fingerprints: 'fp_',
  ips: 'ip_',
  visitors: 'vis_',
  regenerations: 'regen_',
};

/**
 * Pagination of a related list. The related routes declare paging only
 * (no sort); each list keeps its page under its own URL prefix (`ev_page`,
 * `fp_page_size`, ...), so several can be open on one page.
 *
 * @param relation The related list.
 * @returns Its pagination settings (25 rows per page).
 */
export function relatedPagination(
  relation: IdentityRelation,
): PaginationConfig<never> {
  return {
    sortFields: [],
    defaultPageSize: 25,
    prefix: RELATION_PREFIXES[relation],
  };
}

/** The URL keys a related list owns (cleared when its section closes). */
export function relatedSearchKeys(relation: IdentityRelation): string[] {
  const prefix = RELATION_PREFIXES[relation];
  return [`${prefix}page`, `${prefix}page_size`];
}

/** The enumerated, exact-match filters of the identity lists. */
export interface IdentityListFilters {
  /** `risk_level`: declared by all three lists. */
  risk_level?: RiskLevel;
  /** `provider`: declared by the fingerprint list only. */
  provider?: FingerprintProvider;
}

/** A filter an identity list may declare. */
export type IdentityFilterField = keyof IdentityListFilters;

/** Filters each list declares; nothing else is ever sent. */
export const IDENTITY_FILTER_FIELDS = {
  visitor: ['risk_level'],
  fingerprint: ['provider', 'risk_level'],
  ip: ['risk_level'],
} as const satisfies Readonly<
  Record<IdentityKind, readonly IdentityFilterField[]>
>;

/**
 * Builds the URL codec of an identity list's filters. A value outside the
 * enumeration is dropped, never sent: there is no free-text search over
 * identity data.
 *
 * @param fields The filters the list declares.
 * @returns The codec; its keys are the wire names.
 */
export function createIdentityFiltersCodec(
  fields: readonly IdentityFilterField[],
): SearchParamsCodec<IdentityListFilters> {
  const clean = (state: {
    risk_level?: string;
    provider?: string;
  }): IdentityListFilters => {
    const filters: IdentityListFilters = {};
    const risk = fields.includes('risk_level')
      ? parseEnumParam(state.risk_level, RISK_LEVELS)
      : undefined;
    const provider = fields.includes('provider')
      ? parseEnumParam(state.provider, FINGERPRINT_PROVIDERS)
      : undefined;
    if (risk !== undefined) {
      filters.risk_level = risk;
    }
    if (provider !== undefined) {
      filters.provider = provider;
    }
    return filters;
  };
  return {
    keys: [...fields],
    parse: (raw) => clean({ risk_level: raw.risk_level, provider: raw.provider }),
    serialize: (state) => {
      const filters = clean(state);
      return { risk_level: filters.risk_level, provider: filters.provider };
    },
  };
}

/** URL key that lists the open related sections of a detail page. */
export const OPEN_SECTIONS_KEY = 'open';

/**
 * Builds the URL codec of a detail page's open sections
 * (`?open=events,ips`). A related list is requested only while its section
 * is open, so the URL states exactly which reads a page makes.
 *
 * @param kind The kind of record.
 * @returns The codec; names outside the kind's relations are dropped and
 *   the rest is kept in the page's display order.
 */
export function createOpenSectionsCodec(
  kind: IdentityKind,
): SearchParamsCodec<{ open: IdentityRelation[] }> {
  const allowed: readonly IdentityRelation[] = RELATIONS_BY_KIND[kind];
  const clean = (names: readonly string[]): IdentityRelation[] =>
    allowed.filter((relation) => names.includes(relation));
  return {
    keys: [OPEN_SECTIONS_KEY],
    parse: (raw) => ({
      open: clean((raw[OPEN_SECTIONS_KEY] ?? '').split(',')),
    }),
    serialize: (state) => {
      const open = clean(state.open);
      return {
        [OPEN_SECTIONS_KEY]: open.length === 0 ? undefined : open.join(','),
      };
    },
  };
}

/** Singular, lower-case name of each kind, for messages. */
export const IDENTITY_KIND_NOUNS: Readonly<Record<IdentityKind, string>> = {
  visitor: 'visitor profile',
  fingerprint: 'fingerprint',
  ip: 'IP network',
};
