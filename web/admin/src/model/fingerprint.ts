import { isIdentityId } from './identityId';
import type { ServerTime } from './linkAnalytics';
import type { PaginationConfig } from './pagination';

/**
 * Fingerprints (`fingerprint.list` / `fingerprint.get`; Task 05.0 backend
 * spec 02). Reconciled against the real listener in Task 05.0/05
 * (`e2e/contract.spec.ts` pins the routes; the key sets of
 * populated rows are the backend tests', mirrored by `identity.test.ts`).
 */

/** Keys of a `FingerprintView`, exactly as the spec lists them. */
export const FINGERPRINT_KEYS = [
  'id',
  'visitor_profile_id',
  'provider',
  'confidence',
  'first_seen_at',
  'last_seen_at',
  'redirect_count',
  'current_risk_score',
  'current_risk_level',
] as const;

/** One fingerprint. Every identifier is an opaque surrogate id. */
export interface FingerprintView {
  /** Surrogate id of the fingerprint. */
  id: string;
  /** Surrogate id of the profile it belongs to; absent when it has none. */
  visitor_profile_id?: string;
  /** Name of the provider that produced it. Shown as text. */
  provider: string;
  /**
   * Provider confidence as the server stored it, `0`-`1`. Capped at `0.5`
   * for identity the server did not verify, `0` for `noop`.
   */
  confidence: number;
  /** First time seen. */
  first_seen_at: ServerTime;
  /** Latest time seen. */
  last_seen_at: ServerTime;
  /** Redirects attributed to the fingerprint. */
  redirect_count: number;
  /** Stored risk score, `0`-`100`; secondary to the level. */
  current_risk_score: number;
  /** `low|medium|high|critical`, as sent: the headline of the risk. */
  current_risk_level: string;
}

/**
 * Names a fingerprint signal may have (the server's fixed allowlist). The
 * console shows a signal only under one of these names: anything else is
 * not rendered at all.
 */
export const FINGERPRINT_SIGNAL_NAMES = [
  'browser_family',
  'browser_major_version',
  'os_family',
  'device_class',
  'confidence',
  'bot',
  'incognito',
  'vpn',
  'proxy',
  'tor',
  'relay',
  'datacenter',
  'tampering',
  'tampering_confidence',
  'anomaly_score',
  'anti_detect_browser',
  'virtual_machine',
  'developer_tools',
] as const;

/** An allowlisted signal name. */
export type FingerprintSignalName = (typeof FINGERPRINT_SIGNAL_NAMES)[number];

/** Display labels of the allowlisted signals. */
export const FINGERPRINT_SIGNAL_LABELS: Readonly<
  Record<FingerprintSignalName, string>
> = {
  browser_family: 'Browser family',
  browser_major_version: 'Browser major version',
  os_family: 'Operating system family',
  device_class: 'Device class',
  confidence: 'Confidence',
  bot: 'Bot',
  incognito: 'Incognito',
  vpn: 'VPN',
  proxy: 'Proxy',
  tor: 'Tor',
  relay: 'Relay',
  datacenter: 'Datacenter',
  tampering: 'Tampering',
  tampering_confidence: 'Tampering confidence',
  anomaly_score: 'Anomaly score',
  anti_detect_browser: 'Anti-detect browser',
  virtual_machine: 'Virtual machine',
  developer_tools: 'Developer tools',
};

/**
 * The signals the server stores as a flag: `"1"` (set) or `"0"` (not set),
 * as text (`FingerprintNormalizer`). The console words them "Yes" / "No";
 * any other value is shown as received.
 */
export const FINGERPRINT_FLAG_SIGNAL_NAMES: readonly FingerprintSignalName[] = [
  'bot',
  'incognito',
  'vpn',
  'proxy',
  'tor',
  'relay',
  'datacenter',
  'tampering',
  'anti_detect_browser',
  'virtual_machine',
  'developer_tools',
];

/**
 * The text shown for a signal value.
 *
 * @param name An allowlisted signal name.
 * @param value The value as the server stored it.
 * @returns `Yes` / `No` for a flag signal holding `1` / `0`; otherwise the
 *   value itself, untouched.
 */
export function signalDisplayValue(
  name: FingerprintSignalName,
  value: string,
): string {
  if (FINGERPRINT_FLAG_SIGNAL_NAMES.includes(name)) {
    if (value === '1') {
      return 'Yes';
    }
    if (value === '0') {
      return 'No';
    }
  }
  return value;
}

/** One normalized signal: a name and a bounded, coarse value. */
export interface FingerprintSignal {
  /** Signal name; meaningful only when it is on the allowlist. */
  name: string;
  /** The value as the server stored it. Untrusted text. */
  value: string;
}

/** `GET /fingerprints/{id}`: the view plus signals and risk reasons. */
export interface FingerprintDetail extends FingerprintView {
  /** Recorded signals; absent when none were recorded. */
  signals?: FingerprintSignal[];
  /**
   * Reasons behind the risk score, as fixed codes (`model/riskReasons.ts`).
   * The server always sends the member; the guard still tolerates its
   * absence.
   */
  risk_reasons?: string[];
}

/**
 * Values the console offers for the `provider` filter of
 * `GET /fingerprints` (the configured provider names, ADR 0004 §10). The
 * server declares the filter as an exact-match string, not as an
 * enumeration; the console still sends nothing outside this list.
 */
export const FINGERPRINT_PROVIDERS = [
  'noop',
  'thumbmark',
  'fingerprint_pro',
] as const;

/** A provider name the filter offers. */
export type FingerprintProvider = (typeof FINGERPRINT_PROVIDERS)[number];

/**
 * Providers whose identity is computed in the visitor's browser and never
 * verified by the server (`thumbmark`, `noop`; Task 06.0 ruling D1). The
 * server caps their confidence and the console labels them, so that such
 * a fingerprint is never read as proof of who a visitor is.
 */
export const CLIENT_REPORTED_PROVIDERS: readonly string[] = ['noop', 'thumbmark'];

/**
 * Tells whether a provider's identity is client-reported.
 *
 * @param provider `provider` as the server sent it.
 * @returns `true` for `thumbmark` and `noop`.
 */
export function isClientReportedProvider(provider: string): boolean {
  return CLIENT_REPORTED_PROVIDERS.includes(provider);
}

/** `sort_by` allowlist of `GET /fingerprints`. */
export const FINGERPRINT_SORT_FIELDS = [
  'last_seen_at',
  'first_seen_at',
  'redirect_count',
  'current_risk_score',
  'confidence',
] as const;

/** A sort field of the fingerprint list. */
export type FingerprintSortField = (typeof FINGERPRINT_SORT_FIELDS)[number];

/** Pagination of the fingerprint list (server default: `last_seen_at desc`). */
export const FINGERPRINT_PAGINATION = {
  sortFields: FINGERPRINT_SORT_FIELDS,
  defaultSortBy: 'last_seen_at',
  defaultSortDirection: 'desc',
} as const satisfies PaginationConfig<FingerprintSortField>;

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isCount(value: unknown): value is number {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0;
}

function isServerTime(value: unknown): value is ServerTime {
  return typeof value === 'string' || isCount(value);
}

function isFiniteNumber(value: unknown): value is number {
  return typeof value === 'number' && Number.isFinite(value);
}

/**
 * Structural check of a received fingerprint; runs in every build.
 *
 * @param body The parsed JSON body, of any shape.
 * @returns `true` when the rendered fields have the right types, both ids
 *   follow the surrogate grammar, `signals` (when present) is an array of
 *   `{name, value}` string pairs and `risk_reasons` (when present) an
 *   array of strings. Never throws.
 */
export function isFingerprintDetail(body: unknown): body is FingerprintDetail {
  if (!isRecord(body)) {
    return false;
  }
  const { visitor_profile_id: profile, signals, risk_reasons: reasons } = body;
  return (
    isIdentityId(body.id) &&
    (profile === undefined || isIdentityId(profile)) &&
    typeof body.provider === 'string' &&
    isFiniteNumber(body.confidence) &&
    isServerTime(body.first_seen_at) &&
    isServerTime(body.last_seen_at) &&
    isCount(body.redirect_count) &&
    isFiniteNumber(body.current_risk_score) &&
    typeof body.current_risk_level === 'string' &&
    (signals === undefined ||
      (Array.isArray(signals) &&
        signals.every(
          (signal) =>
            isRecord(signal) &&
            typeof signal.name === 'string' &&
            typeof signal.value === 'string',
        ))) &&
    (reasons === undefined ||
      (Array.isArray(reasons) &&
        reasons.every((reason) => typeof reason === 'string')))
  );
}
