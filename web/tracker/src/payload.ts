// Request bodies for the public tracking endpoints, shaped against the
// backend as built (src/tracking/tracking_handlers.cpp and
// src/fingerprint/fingerprint_normalizer.cpp). Only the keys named here are
// ever sent; everything else a collector produces stays in the browser.

/** The only provider label this bundle may claim. */
export const PROVIDER = 'thumbmark';

/** Tracking-route body limit, in bytes (`--fingerprint-tracking-max-body-bytes`). */
export const MAX_BODY_BYTES = 16384;

/** Byte cap of one stored signal value (`k_max_signal_value_bytes`). */
export const MAX_SIGNAL_VALUE_BYTES = 128;

/** Byte cap of an identifier value (`k_max_identifier_bytes`). */
export const MAX_IDENTIFIER_BYTES = 256;

/** Upper bound for a reported collection time; anything longer is clamped. */
export const MAX_COLLECTION_DURATION_MS = 60000;

/** Same grammar as the server's `isValidSlug`. */
const SLUG_PATTERN = /^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$/;

/** The fingerprint is an opaque token; anything else is not sent. */
const FINGERPRINT_PATTERN = /^[A-Za-z0-9_-]{8,128}$/;

const BROWSER_FAMILY_PATTERN = /^[A-Za-z][A-Za-z0-9 ]{0,31}$/;
const MAJOR_VERSION_PATTERN = /^\d{1,4}$/;

// C0 controls, DEL and C1 controls: the server strips these at write time.
// eslint-disable-next-line no-control-regex
const CONTROL_CHARACTERS = /[\u0000-\u001f\u007f-\u009f]/g;

/** Closed vocabulary for `os_family`. */
export type OsFamily =
  | 'Windows'
  | 'Android'
  | 'iOS'
  | 'ChromeOS'
  | 'macOS'
  | 'Linux';

/** Closed vocabulary for `device_class`. */
export type DeviceClass = 'desktop' | 'mobile' | 'tablet';

/**
 * Body of `POST /api/v1/tracking/fingerprint`. Every optional key is on the
 * server's fixed signal allowlist (ADR 0004 §12); keys the browser cannot
 * honestly determine (`visitor_id`, `confidence`, `vpn`, `tor`, ...) are
 * never sent, and no key ending in `_hash` exists.
 */
export interface FingerprintPayload {
  slug: string;
  provider: typeof PROVIDER;
  fingerprint: string;
  /** Unix time in seconds. */
  collected_at: number;
  collection_duration_ms?: number;
  browser_family?: string;
  /** Sent as a string: the server reads this signal as text. */
  browser_major_version?: string;
  os_family?: OsFamily;
  device_class?: DeviceClass;
  bot?: boolean;
}

/** Body of `POST /api/v1/tracking/redirect-beacon`: no identity, no signals. */
export interface RedirectBeaconPayload {
  slug: string;
  provider: typeof PROVIDER;
  /** Unix time in seconds. */
  collected_at: number;
}

/** What a collector hands over; untrusted, and only partly forwarded. */
export interface CollectedFingerprint {
  /** The fingerprint token computed for this page load. */
  readonly fingerprint: unknown;
  /** Browser name as detected by the collector, if any. */
  readonly browserName?: unknown;
  /** Full browser version as detected by the collector, if any. */
  readonly browserVersion?: unknown;
  /** How long collection took, in milliseconds. */
  readonly durationMs?: unknown;
}

/** Navigator facts used for the coarse, closed-vocabulary signals. */
export interface ClientHints {
  readonly userAgent?: unknown;
  readonly maxTouchPoints?: unknown;
  readonly webdriver?: unknown;
}

/**
 * Whether `value` is a slug the server would accept.
 * @param value Candidate slug (untrusted).
 * @returns `true` only for a string matching the server's slug grammar.
 */
export function isValidSlug(value: unknown): value is string {
  return typeof value === 'string' && SLUG_PATTERN.test(value);
}

/**
 * Size of `value` once encoded as UTF-8.
 * @param value Text to measure.
 * @returns The byte length.
 */
export function utf8ByteLength(value: string): number {
  return new TextEncoder().encode(value).length;
}

/**
 * Strips control characters and caps the result at `maxBytes` UTF-8 bytes
 * without splitting a code point.
 * @param value Candidate text (untrusted); a non-string yields `''`.
 * @param maxBytes Byte cap.
 * @returns The bounded text, possibly empty.
 */
export function boundText(value: unknown, maxBytes: number): string {
  if (typeof value !== 'string') {
    return '';
  }
  const cleaned = value.replace(CONTROL_CHARACTERS, '').trim();
  let out = '';
  let used = 0;
  for (const codePoint of cleaned) {
    const size = utf8ByteLength(codePoint);
    if (used + size > maxBytes) {
      break;
    }
    out += codePoint;
    used += size;
  }
  return out;
}

function osFamilyOf(userAgent: string, touchPoints: number): OsFamily | undefined {
  if (/Windows/i.test(userAgent)) return 'Windows';
  if (/Android/i.test(userAgent)) return 'Android';
  if (/iPhone|iPad|iPod/i.test(userAgent)) return 'iOS';
  if (/CrOS/.test(userAgent)) return 'ChromeOS';
  if (/Macintosh|Mac OS X/i.test(userAgent)) {
    // iPadOS reports a desktop Safari user agent but has a touch screen.
    return touchPoints > 1 ? 'iOS' : 'macOS';
  }
  if (/Linux|X11/i.test(userAgent)) return 'Linux';
  return undefined;
}

function deviceClassOf(userAgent: string, touchPoints: number): DeviceClass {
  const android = /Android/i.test(userAgent);
  const mobileToken = /Mobi/i.test(userAgent);
  if (
    /iPad|Tablet|PlayBook|Silk/i.test(userAgent) ||
    (android && !mobileToken) ||
    (/Macintosh/i.test(userAgent) && touchPoints > 1)
  ) {
    return 'tablet';
  }
  if (
    mobileToken ||
    android ||
    /iPhone|iPod|IEMobile|Opera Mini|webOS|BlackBerry|Windows Phone/i.test(
      userAgent,
    )
  ) {
    return 'mobile';
  }
  return 'desktop';
}

/**
 * Builds the fingerprint request body by copying allowlisted keys one by
 * one; nothing is spread from the inputs, so an unexpected key can never
 * reach the wire.
 * @param slug A slug already checked with `isValidSlug`.
 * @param collected The collector's result (untrusted).
 * @param hints Navigator facts for the coarse signals.
 * @param nowSeconds Current Unix time in seconds.
 * @returns The body, or `null` when there is no usable fingerprint.
 */
export function buildFingerprintPayload(
  slug: string,
  collected: CollectedFingerprint,
  hints: ClientHints,
  nowSeconds: number,
): FingerprintPayload | null {
  const fingerprint = boundText(collected.fingerprint, MAX_IDENTIFIER_BYTES);
  if (!FINGERPRINT_PATTERN.test(fingerprint)) {
    return null;
  }
  const payload: FingerprintPayload = {
    slug,
    provider: PROVIDER,
    fingerprint,
    collected_at: Math.floor(nowSeconds),
  };

  const duration = collected.durationMs;
  if (typeof duration === 'number' && Number.isFinite(duration)) {
    payload.collection_duration_ms = Math.min(
      MAX_COLLECTION_DURATION_MS,
      Math.max(0, Math.round(duration)),
    );
  }

  const family = boundText(collected.browserName, MAX_SIGNAL_VALUE_BYTES);
  if (BROWSER_FAMILY_PATTERN.test(family) && family !== 'unknown') {
    payload.browser_family = family;
  }
  const major = boundText(collected.browserVersion, MAX_SIGNAL_VALUE_BYTES)
    .split('.')[0];
  if (major !== undefined && MAJOR_VERSION_PATTERN.test(major)) {
    payload.browser_major_version = major;
  }

  const userAgent = typeof hints.userAgent === 'string' ? hints.userAgent : '';
  const touchPoints =
    typeof hints.maxTouchPoints === 'number' ? hints.maxTouchPoints : 0;
  if (userAgent !== '') {
    const os = osFamilyOf(userAgent, touchPoints);
    if (os !== undefined) {
      payload.os_family = os;
    }
    payload.device_class = deviceClassOf(userAgent, touchPoints);
  }
  payload.bot = hints.webdriver === true;
  return payload;
}

/**
 * Builds the redirect-beacon request body.
 * @param slug A slug already checked with `isValidSlug`.
 * @param nowSeconds Current Unix time in seconds.
 * @returns The body.
 */
export function buildRedirectBeaconPayload(
  slug: string,
  nowSeconds: number,
): RedirectBeaconPayload {
  return { slug, provider: PROVIDER, collected_at: Math.floor(nowSeconds) };
}
