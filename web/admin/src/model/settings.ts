/**
 * Server settings as the console shows them (`GET /admin/api/v1/settings`
 * -> `system.info`, ADR 0004 §9, ruling D5).
 *
 * The answer is an allowlist of non-secret facts. It never holds the
 * analytics salt, an API key, a DSN, a key path, the data directory or a
 * bind address, and the console has no way to change any of it: there is
 * no `settings.set`.
 */

/** Path of the settings route below `/admin/api/v1`. */
export const SETTINGS_PATH = '/settings';

/** The `privacy` object of `system.info`. */
export interface PrivacySettings {
  /** Days identity rows (profiles, fingerprints, networks) are kept. */
  identity_retention_days: number;
  /** Days audit rows are kept. */
  audit_retention_days: number;
  /** How coarse a stored / shown IP network is, e.g. `ipv4_24_ipv6_48`. */
  coarse_ip_granularity: string;
  /** Fingerprint provider mode, e.g. `noop`, `thumbmark`. */
  fingerprint_provider: string;
  /** Whether visitor tracking is switched on. */
  tracking_enabled: boolean;
  /** Masking posture label; `coarse` for every role. */
  masking: string;
}

/** The body of `GET /settings`. */
export interface SystemSettings {
  /** Server version. */
  version: string;
  /** Storage backend names (allowlisted; `unknown` for anything else). */
  backend: {
    metadata: string;
    cache: string;
    analytics: string;
    rate_limit: string;
  };
  /** Whether links survive a restart. */
  persistent: boolean;
  /** Whether the **current session** is read-only. */
  read_only: boolean;
  /** Shortener behaviour. */
  shortener: {
    base_domain: string;
    generated_slug_length: number;
    default_redirect_type: string;
    default_expiry_seconds: number | null;
    allow_private_targets: boolean;
    analytics_enabled: boolean;
    max_request_body_bytes: number;
    max_request_target_length: number;
    request_id_max_length: number;
  };
  /** Privacy and retention policy. */
  privacy: PrivacySettings;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isCount(value: unknown): value is number {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0;
}

function allStrings(record: Record<string, unknown>, keys: readonly string[]) {
  return keys.every((key) => typeof record[key] === 'string');
}

/**
 * Structural check of the settings body; runs in every build.
 *
 * @param body A parsed response body.
 * @returns `true` when every member the page shows is present and of the
 *   expected type.
 */
export function isSystemSettings(body: unknown): body is SystemSettings {
  if (!isRecord(body) || typeof body.version !== 'string') {
    return false;
  }
  const { backend, shortener, privacy } = body;
  return (
    isRecord(backend) &&
    allStrings(backend, ['metadata', 'cache', 'analytics', 'rate_limit']) &&
    typeof body.persistent === 'boolean' &&
    typeof body.read_only === 'boolean' &&
    isRecord(shortener) &&
    allStrings(shortener, ['base_domain', 'default_redirect_type']) &&
    isCount(shortener.generated_slug_length) &&
    (shortener.default_expiry_seconds === null ||
      isCount(shortener.default_expiry_seconds)) &&
    typeof shortener.allow_private_targets === 'boolean' &&
    typeof shortener.analytics_enabled === 'boolean' &&
    isCount(shortener.max_request_body_bytes) &&
    isCount(shortener.max_request_target_length) &&
    isCount(shortener.request_id_max_length) &&
    isRecord(privacy) &&
    isCount(privacy.identity_retention_days) &&
    isCount(privacy.audit_retention_days) &&
    allStrings(privacy, [
      'coarse_ip_granularity',
      'fingerprint_provider',
      'masking',
    ]) &&
    typeof privacy.tracking_enabled === 'boolean'
  );
}

/**
 * A retention window in words.
 *
 * @param days The configured number of days.
 * @returns E.g. `90 days`; `0` (the server's value for a switched-off
 *   window) reads "Not removed automatically".
 */
export function describeRetention(days: number): string {
  if (days === 0) {
    return 'Not removed automatically (automatic removal is off)';
  }
  return days === 1 ? '1 day' : `${days.toLocaleString('en-US')} days`;
}

const GRANULARITY_TEXT: Readonly<Record<string, string>> = {
  ipv4_24_ipv6_48:
    'Networks only: the first three numbers of an IPv4 address (/24) and ' +
    'the first 48 bits of an IPv6 address (/48). A full address is never ' +
    'stored or shown.',
};

/**
 * The coarse-IP granularity in words.
 *
 * @param value `privacy.coarse_ip_granularity`.
 * @returns The explanation of a known value; an unknown one is named as
 *   it is.
 */
export function describeIpGranularity(value: string): string {
  return (
    GRANULARITY_TEXT[value] ??
    `Networks only, never a full address (granularity: ${value}).`
  );
}

const PROVIDER_TEXT: Readonly<Record<string, string>> = {
  noop: 'None (no fingerprint is collected)',
  thumbmark: 'ThumbmarkJS (computed in the browser)',
  fingerprint_pro: 'Fingerprint Pro (verified on the server)',
};

/**
 * The fingerprint provider in words.
 *
 * @param value `privacy.fingerprint_provider`.
 * @returns The provider's description; an unknown one is named as it is.
 */
export function describeFingerprintProvider(value: string): string {
  return PROVIDER_TEXT[value] ?? value;
}

const MASKING_TEXT: Readonly<Record<string, string>> = {
  coarse:
    'Coarse for every role: IP addresses as networks, visitors and ' +
    'fingerprints as console-only ids. No role sees more.',
};

/**
 * The masking posture in words.
 *
 * @param value `privacy.masking`.
 * @returns The explanation of a known value; an unknown one is named as
 *   it is.
 */
export function describeMasking(value: string): string {
  return MASKING_TEXT[value] ?? value;
}

/**
 * A duration in whole seconds, in words.
 *
 * @param seconds The duration, or `null` for "none".
 * @returns E.g. `Never (links do not expire by default)`, `7 days`,
 *   `90 minutes`, `45 seconds`.
 */
export function describeExpiry(seconds: number | null): string {
  if (seconds === null) {
    return 'Never (links do not expire by default)';
  }
  if (seconds % 86_400 === 0 && seconds > 0) {
    const days = seconds / 86_400;
    return days === 1 ? '1 day' : `${days.toLocaleString('en-US')} days`;
  }
  if (seconds % 60 === 0 && seconds > 0) {
    return `${(seconds / 60).toLocaleString('en-US')} minutes`;
  }
  return `${seconds.toLocaleString('en-US')} seconds`;
}
