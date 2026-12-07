// Public tracker entry point (Task 06.0 subtask 04).
//
// Built as one classic script, `dist/tracker.js`, exposing the global
// `UrlShortenerTracker`. It is NOT deployed in this milestone: no server
// route serves it and no public page embeds it. A host page that embeds it
// must be same-origin with the tracking endpoints and set
//
//   Content-Security-Policy: default-src 'none'; script-src 'self'; connect-src 'self'
//
// which rules out an inline bootstrap, so the slug can be passed as a data
// attribute instead:
//
//   <script src="/tracker.js" data-slug="abc123" defer></script>

import { createTracker } from './fingerprint_client';
import type { TrackOutcome } from './fingerprint_client';

export type { TrackOutcome };

const tracker = createTracker();

/**
 * Collects a ThumbmarkJS fingerprint and posts it to
 * `POST /api/v1/tracking/fingerprint`, at most once per page load. A silent
 * no-op when Global Privacy Control or Do Not Track is set. Never throws,
 * never rejects, stores nothing in the browser, and does not delay
 * navigation.
 * @param slug The short-link slug this page view belongs to.
 * @returns What happened locally (never the server's answer).
 */
export function trackFingerprint(slug: string): Promise<TrackOutcome> {
  return tracker.trackFingerprint(slug);
}

/**
 * Posts the identity-free beacon to `POST /api/v1/tracking/redirect-beacon`,
 * at most once per page load. A silent no-op when Global Privacy Control or
 * Do Not Track is set. Never throws.
 * @param slug The short-link slug this page view belongs to.
 * @returns What happened locally (never the server's answer).
 */
export function sendRedirectBeacon(slug: string): TrackOutcome {
  return tracker.sendRedirectBeacon(slug);
}

// `document.currentScript` is set only while a classic script runs, so this
// starts nothing when the module is imported (tests, bundlers).
const script = typeof document === 'undefined' ? null : document.currentScript;
const slug = typeof HTMLScriptElement !== 'undefined'
  && script instanceof HTMLScriptElement
  ? script.dataset.slug
  : undefined;
if (slug !== undefined) {
  void trackFingerprint(slug);
}
