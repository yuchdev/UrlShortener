import { HttpResponse } from 'msw';

import { RISK_LEVELS } from '../../model/filters';
import {
  FINGERPRINT_PROVIDERS,
  FINGERPRINT_SORT_FIELDS,
  type FingerprintSignal,
  type FingerprintView,
} from '../../model/fingerprint';
import {
  IDENTITY_FILTER_FIELDS,
  RELATIONS_BY_KIND,
  type IdentityEventItem,
  type IdentityKind,
  type IdentityRelation,
} from '../../model/identity';
import { IDENTITY_ID_PATTERN } from '../../model/identityId';
import { IP_SORT_FIELDS, type IpView } from '../../model/ipAddress';
import {
  VISITOR_PROFILE_SORT_FIELDS,
  type VisitorProfileView,
} from '../../model/visitorProfile';
import { paginate, parseDeclaredQuery } from './consoleUsers';
import {
  apiErrorResponse,
  mockBackend,
  rejectUnlessAuthorized,
} from './mockBackend';

/**
 * Mock of the identity explorer routes (Task 05.0; backend specs 01 / 02,
 * ADR 0004 §6/§7/§11 as amended 2026-12-03). Reconciled against the real
 * listener in Task 05.0/05: `e2e/contract.spec.ts` pins the same
 * statuses, messages, check order and key sets on the running server, and
 * `identity.test.ts` pins them here. What it models:
 *
 *  - fifteen `GET` routes: `/visitor-profiles`, `/fingerprints`, `/ips`,
 *    each with `/{id}` and three fixed relation sub-paths
 *    (`visitor`: `events|fingerprints|ips`; `fingerprint`:
 *    `events|ips|regenerations`; `ip`: `events|fingerprints|visitors`);
 *  - the order of the checks: session (`401 not_authenticated`); the
 *    `{id}` grammar `^[0-9a-f]{32}$` (`400 invalid_request`, before
 *    anything is looked up); the identity rate budget, which is separate
 *    from the generic read budget (`429 rate_limited` + `Retry-After`);
 *    the strict query parser (`400 invalid_request` for an undeclared,
 *    repeated or malformed parameter); the Admin check (`403
 *    not_authorized`, "permission denied" - every identity command
 *    requires the registry `write` permission); then, on the object
 *    routes only, `404 not_found` ("visitor not found", "fingerprint not
 *    found", "ip not found") for a well-formed unknown id. A related
 *    list of an unknown id is NOT an error: it is an empty page;
 *  - lists declare `page`, `page_size`, `sort_by`, `sort_direction` and
 *    their filters (`risk_level`, an enumeration, everywhere; `provider`,
 *    an exact-match string, on fingerprints) and nothing else; `sort_by`
 *    and `sort_direction` come together or not at all; the default order
 *    is `last_seen_at desc`; related lists declare `page`, `page_size`
 *    only and are newest first; the object routes declare no parameter;
 *  - the ruled envelope `{items,total,page,page_size}` with no extra
 *    member (no `tracking` flag);
 *  - items carry exactly the keys the server sends: surrogate ids only,
 *    the coarse network as `ip_coarse`, an origin-only `referrer` that is
 *    always present (empty for direct traffic), timestamps as epoch
 *    seconds, `risk_reasons` always present, `signals` omitted when none
 *    are recorded, a regeneration row of `{occurred_at}` alone; absent
 *    optionals are omitted, never `null`; no stored digest under any key.
 *
 * The default data set is EMPTY, like a server that collects no tracking
 * data yet. `seedSample()` installs a small, obviously synthetic one
 * (RFC 5737 / RFC 3849 documentation networks, `example` referrers).
 *
 * The populated fixtures follow what the tracking writer of Task 06.0
 * stores (reconciled against the real listener in Task 06.0/05,
 * `e2e/identity-populated.spec.ts`): a risk score of `0`-`100` whose level
 * follows the default thresholds (25 / 50 / 75); a confidence at the cap
 * of its provider (`0.5` for `thumbmark` and unverified `fingerprint_pro`,
 * `0` for `noop`);
 * signal flags as the text `"1"` / `"0"`; risk reasons as the analyzer's
 * fixed codes (`model/riskReasons.ts`).
 */

/** `Retry-After` (seconds) of the mock's identity-budget `429` answers. */
export const MOCK_IDENTITY_RETRY_AFTER_SECONDS = 23;

/**
 * Builds a synthetic surrogate id: a two-character kind marker, a
 * six-digit hex counter, then zeros. Obviously fake, yet inside the
 * grammar; the counter comes first so that the shortened display form
 * (the first eight characters) tells the fixtures apart.
 *
 * @param kind What the id is for.
 * @param index An integer in `0..0xffffff`.
 * @returns 32 lowercase hex digits.
 */
export function mockIdentityId(kind: IdentityKind, index: number): string {
  const marker = { visitor: 'a1', fingerprint: 'f1', ip: 'c1' }[kind];
  return `${marker}${index.toString(16).padStart(6, '0')}${'0'.repeat(24)}`;
}

/** A fingerprint of the mock: the view plus what the detail route adds. */
export interface MockFingerprint extends FingerprintView {
  /** Recorded signals; omitted from the response when empty. */
  signals?: FingerprintSignal[];
  /** Risk reasons; always sent, empty by default. */
  risk_reasons?: string[];
}

/**
 * An event of the mock. The three ids tie it to the records it belongs
 * to; they are the mock's join keys and are never part of a response.
 */
export interface MockIdentityEvent extends IdentityEventItem {
  /** Surrogate id of the visitor profile. */
  visitor_profile_id?: string;
  /** Surrogate id of the fingerprint. */
  fingerprint_id?: string;
  /** Surrogate id of the IP record. */
  ip_id?: string;
}

/** A regeneration of the mock. */
export interface MockRegeneration {
  /** When it happened (epoch seconds). */
  occurred_at: number;
  /** Surrogate id of the fingerprint it belongs to. */
  fingerprint_id: string;
}

/** Everything the identity mock serves. */
export interface MockIdentityData {
  visitors: VisitorProfileView[];
  fingerprints: MockFingerprint[];
  ips: IpView[];
  events: MockIdentityEvent[];
  regenerations: MockRegeneration[];
}

function emptyData(): MockIdentityData {
  return { visitors: [], fingerprints: [], ips: [], events: [], regenerations: [] };
}

/** Newest instant of the fixtures: 2026-11-01T12:00:00Z, epoch seconds. */
export const MOCK_IDENTITY_BASE_SECONDS = Date.UTC(2026, 10, 1, 12, 0, 0) / 1000;
const BASE_SECONDS = MOCK_IDENTITY_BASE_SECONDS;

// Identity timestamps are epoch seconds on the wire, so are the fixtures'.

/** Lowest score of each level under the server's default thresholds. */
const LEVEL_FLOOR: Readonly<Record<string, number>> = {
  low: 0,
  medium: 25,
  high: 50,
  critical: 75,
};

/**
 * A score inside the band of a level, as the real scorer would store it.
 *
 * @param level The level of the fixture.
 * @param seed Varies the score within the band.
 * @returns `floor(level) + seed % 25`.
 */
function scoreIn(level: string, seed: number): number {
  return (LEVEL_FLOOR[level] ?? 0) + (seed % 25);
}

/** The most confidence the server stores for a provider it did not verify. */
function confidenceOf(provider: string): number {
  return provider === 'noop' ? 0 : 0.5;
}

/**
 * Builds visitor-profile fixtures.
 *
 * @param count How many.
 * @returns Profiles `1..count`; a higher index was seen earlier, has fewer
 *   redirects and cycles through the risk levels.
 */
export function makeVisitorProfiles(count: number): VisitorProfileView[] {
  return Array.from({ length: count }, (_, offset) => {
    const index = offset + 1;
    const level = RISK_LEVELS[index % RISK_LEVELS.length] ?? 'low';
    return {
      id: mockIdentityId('visitor', index),
      primary_fingerprint_id: mockIdentityId('fingerprint', index),
      first_seen_at: BASE_SECONDS - index * 7200,
      last_seen_at: BASE_SECONDS - index * 600,
      redirect_count: 1000 - index,
      known_fingerprint_count: 1 + (index % 3),
      known_ip_count: 1 + (index % 2),
      regeneration_attempt_count: index % 4,
      current_risk_score: scoreIn(level, index * 7),
      current_risk_level: level,
    };
  });
}

/**
 * Builds fingerprint fixtures.
 *
 * @param count How many.
 * @returns Fingerprints `1..count`, each owned by the profile of the same
 *   index, cycling through the providers and the risk levels.
 */
export function makeFingerprints(count: number): MockFingerprint[] {
  return Array.from({ length: count }, (_, offset) => {
    const index = offset + 1;
    const level = RISK_LEVELS[index % RISK_LEVELS.length] ?? 'low';
    const provider =
      FINGERPRINT_PROVIDERS[index % FINGERPRINT_PROVIDERS.length] ?? 'noop';
    return {
      id: mockIdentityId('fingerprint', index),
      visitor_profile_id: mockIdentityId('visitor', index),
      provider,
      confidence: confidenceOf(provider),
      first_seen_at: BASE_SECONDS - index * 7200,
      last_seen_at: BASE_SECONDS - index * 600,
      redirect_count: 500 - index,
      current_risk_score: scoreIn(level, index * 11),
      current_risk_level: level,
      risk_reasons: [],
    };
  });
}

/**
 * Builds IP-record fixtures on documentation networks.
 *
 * @param count How many.
 * @returns Records `1..count`: `203.0.113.0/24`, `198.51.100.0/24`,
 *   `192.0.2.0/24`, then `2001:db8:N::/48`.
 */
export function makeIps(count: number): IpView[] {
  const v4 = ['203.0.113.0/24', '198.51.100.0/24', '192.0.2.0/24'];
  return Array.from({ length: count }, (_, offset) => {
    const index = offset + 1;
    const level = RISK_LEVELS[index % RISK_LEVELS.length] ?? 'low';
    return {
      id: mockIdentityId('ip', index),
      ip_coarse: v4[offset] ?? `2001:db8:${index.toString(16)}::/48`,
      first_seen_at: BASE_SECONDS - index * 7200,
      last_seen_at: BASE_SECONDS - index * 600,
      redirect_count: 300 - index,
      current_risk_score: scoreIn(level, index * 17),
      current_risk_level: level,
    };
  });
}

/**
 * Signals of the sample fingerprint, in the order the server's normalizer
 * writes them: a virtual machine behind a VPN.
 */
export const MOCK_SAMPLE_SIGNALS: readonly FingerprintSignal[] = [
  { name: 'browser_family', value: 'ExampleBrowser' },
  { name: 'browser_major_version', value: '120' },
  { name: 'os_family', value: 'ExampleOS' },
  { name: 'device_class', value: 'desktop' },
  { name: 'confidence', value: '0.5' },
  { name: 'bot', value: '0' },
  { name: 'incognito', value: '0' },
  { name: 'vpn', value: '1' },
  { name: 'proxy', value: '0' },
  { name: 'tor', value: '0' },
  { name: 'relay', value: '0' },
  { name: 'datacenter', value: '0' },
  { name: 'tampering', value: '0' },
  { name: 'tampering_confidence', value: '0' },
  { name: 'anomaly_score', value: '0' },
  { name: 'anti_detect_browser', value: '0' },
  { name: 'virtual_machine', value: '1' },
  { name: 'developer_tools', value: '0' },
];

/** Risk reasons of the sample fingerprint: the analyzer's codes. */
export const MOCK_SAMPLE_REASONS: readonly string[] = [
  'virtual_machine_detected',
  'vpn_proxy_tor_or_relay_detected',
];

/**
 * The sample data set: three profiles, three fingerprints, three networks,
 * thirty events of profile 1 / fingerprint 1 spread over the networks, and
 * two regenerations of fingerprint 1. Fingerprint 1 (`thumbmark`) carries
 * the signals the server stores for every fingerprint - the four coarse
 * descriptions, the confidence, the flags as `"1"` / `"0"`, the two ratios
 * - and the two reasons its flags give (20 + 20 points: `medium`).
 */
export function sampleIdentityData(): MockIdentityData {
  const fingerprints = makeFingerprints(3);
  const first = fingerprints[0];
  if (first !== undefined) {
    first.signals = MOCK_SAMPLE_SIGNALS.map((signal) => ({ ...signal }));
    first.risk_reasons = [...MOCK_SAMPLE_REASONS];
    first.current_risk_score = 40;
    first.current_risk_level = 'medium';
  }
  return {
    visitors: makeVisitorProfiles(3),
    fingerprints,
    ips: makeIps(3),
    events: Array.from({ length: 30 }, (_, index) => ({
      occurred_at: BASE_SECONDS - (index + 1) * 300,
      slug: index % 2 === 0 ? 'promo' : 'launch-2026',
      risk_level: RISK_LEVELS[index % RISK_LEVELS.length] ?? 'low',
      referrer: index % 3 === 0 ? '' : 'https://news.example',
      visitor_profile_id: mockIdentityId('visitor', 1),
      fingerprint_id: mockIdentityId('fingerprint', 1),
      ip_id: mockIdentityId('ip', 1 + (index % 2)),
    })),
    regenerations: [
      {
        occurred_at: BASE_SECONDS - 4000,
        fingerprint_id: mockIdentityId('fingerprint', 1),
      },
      {
        occurred_at: BASE_SECONDS - 9000,
        fingerprint_id: mockIdentityId('fingerprint', 1),
      },
    ],
  };
}

let data = emptyData();
let rateLimited = 0;

/** Test-facing controls of the identity mock. */
export const mockIdentity = {
  /** Restores the empty default and the unspent budget. */
  reset(): void {
    data = emptyData();
    rateLimited = 0;
  },
  /** Replaces parts of the data set; the rest becomes empty. */
  seed(next: Partial<MockIdentityData>): void {
    data = { ...emptyData(), ...next };
  },
  /** Installs {@link sampleIdentityData} and returns it. */
  seedSample(): MockIdentityData {
    data = sampleIdentityData();
    return data;
  },
  /**
   * Makes the identity rate budget look spent: the next `count` identity
   * requests (all of them by default) answer `429 rate_limited` with
   * {@link MOCK_IDENTITY_RETRY_AFTER_SECONDS}; `0` restores service. The
   * generic read budget (`mockBackend.rateLimitReads`) does not apply to
   * these routes, and this one applies to no other.
   *
   * @param count How many requests to refuse.
   */
  rateLimit(count = Number.POSITIVE_INFINITY): void {
    rateLimited = count;
  },
  /** The data being served. */
  get data(): MockIdentityData {
    return data;
  },
};

function invalid(message: string): Response {
  return apiErrorResponse(400, 'invalid_request', message);
}

/** The checks every identity route makes before it parses its query. */
function admit(request: Request, id?: string): Response | null {
  const rejection = rejectUnlessAuthorized(request);
  if (rejection !== null) {
    return rejection;
  }
  if (id !== undefined && !IDENTITY_ID_PATTERN.test(id)) {
    return invalid('invalid id');
  }
  if (rateLimited > 0) {
    rateLimited -= 1;
    const response = apiErrorResponse(429, 'rate_limited', 'too many requests');
    response.headers.set(
      'Retry-After',
      String(MOCK_IDENTITY_RETRY_AFTER_SECONDS),
    );
    return response;
  }
  return null;
}

/** The Admin check; runs after the query was parsed. */
function refuseUnlessAdmin(): Response | null {
  return mockBackend.session?.role === 'admin'
    ? null
    : apiErrorResponse(403, 'not_authorized', 'permission denied');
}

function timeOf(value: string | number): number {
  return typeof value === 'number' ? value : Date.parse(value) / 1000;
}

const SORT_FIELDS: Readonly<Record<IdentityKind, readonly string[]>> = {
  visitor: VISITOR_PROFILE_SORT_FIELDS,
  fingerprint: FINGERPRINT_SORT_FIELDS,
  ip: IP_SORT_FIELDS,
};

type Row = { id: string } & Record<string, unknown>;

function sortValue(row: Row, field: string): number {
  const value = row[field];
  if (typeof value === 'number') {
    return value;
  }
  return typeof value === 'string' ? timeOf(value) : 0;
}

function toFingerprintView(row: MockFingerprint): FingerprintView {
  const view: MockFingerprint = { ...row };
  delete view.signals;
  delete view.risk_reasons;
  return view;
}

function rowsOf(kind: IdentityKind): Row[] {
  if (kind === 'visitor') {
    return data.visitors.map((row) => ({ ...row }));
  }
  if (kind === 'fingerprint') {
    return data.fingerprints.map((row) => ({ ...toFingerprintView(row) }));
  }
  return data.ips.map((row) => ({ ...row }));
}

/** `GET /{collection}` -> `visitor.list` / `fingerprint.list` / `ip.list`. */
export function identityListResponse(
  request: Request,
  kind: IdentityKind,
): Response {
  const rejection = admit(request);
  if (rejection !== null) {
    return rejection;
  }
  const query = parseDeclaredQuery(new URL(request.url).search, [
    'page',
    'page_size',
    'sort_by',
    'sort_direction',
    ...IDENTITY_FILTER_FIELDS[kind],
  ]);
  if (query instanceof Response) {
    return query;
  }
  if (query.has('sort_by') !== query.has('sort_direction')) {
    return invalid('sort_by and sort_direction must be supplied together');
  }
  const sortBy = query.get('sort_by') ?? 'last_seen_at';
  if (!SORT_FIELDS[kind].includes(sortBy)) {
    return invalid('invalid sort_by');
  }
  const direction = query.get('sort_direction') ?? 'desc';
  if (direction !== 'asc' && direction !== 'desc') {
    return invalid('sort_direction must be asc or desc');
  }
  const risk = query.get('risk_level');
  if (risk !== undefined && !RISK_LEVELS.some((level) => level === risk)) {
    return invalid('risk_level: not_in_enum');
  }
  // An exact-match string on the server, not an enumeration: a name no
  // fingerprint has simply matches nothing. The empty value is no filter.
  const provider = query.get('provider') || undefined;
  const refused = refuseUnlessAdmin();
  if (refused !== null) {
    return refused;
  }
  const sign = direction === 'asc' ? 1 : -1;
  const rows = rowsOf(kind)
    .filter(
      (row) =>
        (risk === undefined || row.current_risk_level === risk) &&
        (provider === undefined || row.provider === provider),
    )
    .sort(
      (left, right) =>
        sign * (sortValue(left, sortBy) - sortValue(right, sortBy)) ||
        (left.id < right.id ? -1 : Number(left.id > right.id)),
    );
  const page = paginate(query, rows);
  return page instanceof Response ? page : HttpResponse.json(page);
}

function findRecord(kind: IdentityKind, id: string): Row | undefined {
  return rowsOf(kind).find((row) => row.id === id);
}

const NOT_FOUND_MESSAGES: Readonly<Record<IdentityKind, string>> = {
  visitor: 'visitor not found',
  fingerprint: 'fingerprint not found',
  ip: 'ip not found',
};

const KEY_OF_KIND = {
  visitor: 'visitor_profile_id',
  fingerprint: 'fingerprint_id',
  ip: 'ip_id',
} as const;

function eventsOf(kind: IdentityKind, id: string): MockIdentityEvent[] {
  return data.events
    .filter((event) => event[KEY_OF_KIND[kind]] === id)
    .sort((left, right) => timeOf(right.occurred_at) - timeOf(left.occurred_at));
}

function distinct(ids: readonly (string | undefined)[]): string[] {
  return [...new Set(ids.filter((id): id is string => id !== undefined))];
}

function newestFirst<T extends { last_seen_at: string | number }>(
  rows: readonly T[],
): T[] {
  return [...rows].sort(
    (left, right) => timeOf(right.last_seen_at) - timeOf(left.last_seen_at),
  );
}

/** The rows of a related list, in the item shape the spec pins. */
function relatedRows(
  kind: IdentityKind,
  id: string,
  relation: IdentityRelation,
): object[] {
  const events = eventsOf(kind, id);
  switch (relation) {
    case 'events':
      return events.map((event) => ({
        occurred_at: event.occurred_at,
        slug: event.slug,
        risk_level: event.risk_level,
        referrer: event.referrer,
      }));
    case 'fingerprints': {
      const ids =
        kind === 'visitor'
          ? data.fingerprints
              .filter((row) => row.visitor_profile_id === id)
              .map((row) => row.id)
          : distinct(events.map((event) => event.fingerprint_id));
      return newestFirst(
        data.fingerprints.filter((row) => ids.includes(row.id)),
      ).map((row) => ({
        id: row.id,
        provider: row.provider,
        confidence: row.confidence,
        last_seen_at: row.last_seen_at,
        current_risk_level: row.current_risk_level,
      }));
    }
    case 'ips': {
      const ids = distinct(events.map((event) => event.ip_id));
      return newestFirst(data.ips.filter((row) => ids.includes(row.id))).map(
        (row) => ({
          id: row.id,
          ip_coarse: row.ip_coarse,
          last_seen_at: row.last_seen_at,
          current_risk_level: row.current_risk_level,
        }),
      );
    }
    case 'visitors': {
      const ids = distinct(events.map((event) => event.visitor_profile_id));
      return newestFirst(
        data.visitors.filter((row) => ids.includes(row.id)),
      ).map((row) => ({
        id: row.id,
        last_seen_at: row.last_seen_at,
        redirect_count: row.redirect_count,
        current_risk_level: row.current_risk_level,
      }));
    }
    case 'regenerations':
      return data.regenerations
        .filter((row) => row.fingerprint_id === id)
        .sort((left, right) => right.occurred_at - left.occurred_at)
        .map((row) => ({ occurred_at: row.occurred_at }));
  }
}

/** `GET /{collection}/{id}` -> `visitor.get` / `fingerprint.get` / `ip.get`. */
export function identityRecordResponse(
  request: Request,
  kind: IdentityKind,
  id: string,
): Response {
  const rejection = admit(request, id);
  if (rejection !== null) {
    return rejection;
  }
  const query = parseDeclaredQuery(new URL(request.url).search, []);
  if (query instanceof Response) {
    return query;
  }
  const refused = refuseUnlessAdmin();
  if (refused !== null) {
    return refused;
  }
  const record = findRecord(kind, id);
  if (record === undefined) {
    return apiErrorResponse(404, 'not_found', NOT_FOUND_MESSAGES[kind]);
  }
  if (kind === 'visitor') {
    return HttpResponse.json({
      ...record,
      related: {
        fingerprints_total: relatedRows(kind, id, 'fingerprints').length,
        ips_total: relatedRows(kind, id, 'ips').length,
        events_total: relatedRows(kind, id, 'events').length,
      },
    });
  }
  if (kind === 'fingerprint') {
    const full = data.fingerprints.find((row) => row.id === id);
    const signals = full?.signals ?? [];
    return HttpResponse.json({
      ...record,
      // Absent when none are recorded - never `null`, never `[]`.
      ...(signals.length === 0 ? {} : { signals }),
      risk_reasons: full?.risk_reasons ?? [],
    });
  }
  return HttpResponse.json(record);
}

/** `GET /{collection}/{id}/{relation}` -> `*.related`. */
export function identityRelatedResponse(
  request: Request,
  kind: IdentityKind,
  id: string,
  relation: IdentityRelation,
): Response {
  const rejection = admit(request, id);
  if (rejection !== null) {
    return rejection;
  }
  const declared: readonly IdentityRelation[] = RELATIONS_BY_KIND[kind];
  if (!declared.includes(relation)) {
    // No such route: the router's terminal answer.
    return apiErrorResponse(404, 'not_found', 'Route not found');
  }
  const query = parseDeclaredQuery(new URL(request.url).search, [
    'page',
    'page_size',
  ]);
  if (query instanceof Response) {
    return query;
  }
  const refused = refuseUnlessAdmin();
  if (refused !== null) {
    return refused;
  }
  // No existence check: the related list of an id nobody has is empty.
  const page = paginate(query, relatedRows(kind, id, relation));
  return page instanceof Response ? page : HttpResponse.json(page);
}
