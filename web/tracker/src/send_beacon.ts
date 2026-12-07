import { MAX_BODY_BYTES, utf8ByteLength } from './payload';

/** Same-origin path of the fingerprint ingest endpoint. */
export const FINGERPRINT_PATH = '/api/v1/tracking/fingerprint';

/** Same-origin path of the redirect-beacon ingest endpoint. */
export const REDIRECT_BEACON_PATH = '/api/v1/tracking/redirect-beacon';

/** The one media type the tracking endpoints accept. */
export const CONTENT_TYPE = 'application/json';

/** The browser transports the sender may use. */
export interface BeaconTransport {
  /** `navigator.sendBeacon`, when the browser has it. */
  readonly sendBeacon?: (url: string, data: Blob) => boolean;
  /** `fetch`, used only when `sendBeacon` is unavailable. */
  readonly fetch?: (url: string, init: RequestInit) => Promise<unknown>;
}

function browserTransport(): BeaconTransport {
  const nav: Navigator | undefined =
    typeof navigator === 'undefined' ? undefined : navigator;
  return {
    sendBeacon:
      typeof nav?.sendBeacon === 'function'
        ? (url, data) => nav.sendBeacon(url, data)
        : undefined,
    fetch:
      typeof fetch === 'function' ? (url, init) => fetch(url, init) : undefined,
  };
}

function ignore(): void {
  // Every outcome of a tracking POST is silent by design.
}

/**
 * Posts one JSON body to a first-party tracking endpoint, once.
 *
 * Uses `navigator.sendBeacon`; falls back to `fetch(..., { keepalive: true })`
 * only when `sendBeacon` is missing or throws. The call is fire-and-forget:
 * it never waits for, reads or reports the response (`204`, `400`, `413`,
 * `415`, `429` and network failures are all ignored), never retries, never
 * throws, and never blocks navigation.
 *
 * @param path Same-origin endpoint path.
 * @param body Serialized JSON body.
 * @param transport Transports to use; defaults to the browser's own.
 * @returns `true` when the body was handed to the browser for delivery;
 *   `false` when it was over the body limit, when the browser refused to
 *   queue it, or when no transport exists. Says nothing about the server.
 */
export function postTracking(
  path: string,
  body: string,
  transport: BeaconTransport = browserTransport(),
): boolean {
  try {
    if (utf8ByteLength(body) > MAX_BODY_BYTES) {
      return false;
    }
    if (transport.sendBeacon !== undefined) {
      try {
        return transport.sendBeacon(path, new Blob([body], { type: CONTENT_TYPE }));
      } catch {
        // Some engines reject a JSON beacon outright; use fetch below.
      }
    }
    if (transport.fetch === undefined) {
      return false;
    }
    transport
      .fetch(path, {
        method: 'POST',
        headers: { 'Content-Type': CONTENT_TYPE },
        body,
        keepalive: true,
        credentials: 'omit',
        cache: 'no-store',
      })
      .then(ignore, ignore);
    return true;
  } catch {
    return false;
  }
}

/**
 * Posts a fingerprint body to `POST /api/v1/tracking/fingerprint`.
 * @param body Serialized `FingerprintPayload`.
 * @param transport Transports to use; defaults to the browser's own.
 * @returns See `postTracking`.
 */
export function sendFingerprint(
  body: string,
  transport?: BeaconTransport,
): boolean {
  return postTracking(FINGERPRINT_PATH, body, transport);
}

/**
 * Posts a beacon body to `POST /api/v1/tracking/redirect-beacon`.
 * @param body Serialized `RedirectBeaconPayload`.
 * @param transport Transports to use; defaults to the browser's own.
 * @returns See `postTracking`.
 */
export function sendRedirectBeacon(
  body: string,
  transport?: BeaconTransport,
): boolean {
  return postTracking(REDIRECT_BEACON_PATH, body, transport);
}
