import { getThumbmark } from '@thumbmarkjs/thumbmarkjs';

import { hasOptedOut } from './consent';
import {
  buildFingerprintPayload,
  buildRedirectBeaconPayload,
  isValidSlug,
} from './payload';
import type { ClientHints, CollectedFingerprint } from './payload';
import { sendFingerprint, sendRedirectBeacon } from './send_beacon';

/**
 * ThumbmarkJS options, fixed. No API key and no `simple_request`, so the
 * library makes no API call and therefore reads or writes no `localStorage`
 * entry; `logging: false` turns off its sampled remote log (and the
 * `sessionStorage` marker that goes with it); `collect_beacon: false` turns
 * off its hosted collector. `webrtc` is excluded because it opens a peer
 * connection, which is more than a passive read.
 */
export const THUMBMARK_OPTIONS = {
  logging: false,
  collect_beacon: false,
  cache_api_call: false,
  cache_lifetime_in_ms: 0,
  performance: false,
  timeout: 2000,
  exclude: ['webrtc'],
} as const;

/**
 * What one tracker call did, as seen from the browser. It reflects local
 * facts only and never the server's answer.
 *
 * - `sent`: the body was handed to the browser for delivery.
 * - `opted_out`: Global Privacy Control or Do Not Track is set.
 * - `invalid_slug`: the slug does not match the server's grammar.
 * - `already_sent`: this page load already made its one attempt.
 * - `no_fingerprint`: collection produced nothing usable.
 * - `not_sent`: the browser did not accept the body, or something failed.
 */
export type TrackOutcome =
  | 'sent'
  | 'opted_out'
  | 'invalid_slug'
  | 'already_sent'
  | 'no_fingerprint'
  | 'not_sent';

/** The tracker's seams; the defaults read the real browser. */
export interface TrackerDeps {
  /** Whether the visitor opted out (GPC / DNT). Checked before anything else. */
  optedOut(): boolean;
  /** Computes the fingerprint; `null` when none could be computed. */
  collect(): Promise<CollectedFingerprint | null>;
  /** Navigator facts for the coarse signals. */
  clientHints(): ClientHints;
  /** Current Unix time in seconds. */
  nowSeconds(): number;
  /** Posts a fingerprint body; `true` when handed to the browser. */
  postFingerprint(body: string): boolean;
  /** Posts a redirect-beacon body; `true` when handed to the browser. */
  postRedirectBeacon(body: string): boolean;
}

/** The two operations of the public tracker. */
export interface Tracker {
  /**
   * Collects a ThumbmarkJS fingerprint and posts it once per page load.
   * Does nothing when the visitor opted out. Never throws or rejects.
   * @param slug The short-link slug this page view belongs to.
   * @returns What happened locally.
   */
  trackFingerprint(slug: unknown): Promise<TrackOutcome>;
  /**
   * Posts the identity-free redirect beacon once per page load. Does
   * nothing when the visitor opted out. Never throws.
   * @param slug The short-link slug this page view belongs to.
   * @returns What happened locally.
   */
  sendRedirectBeacon(slug: unknown): TrackOutcome;
}

function field(source: unknown, key: string): unknown {
  return typeof source === 'object' && source !== null
    ? (source as Record<string, unknown>)[key]
    : undefined;
}

/**
 * Computes a fingerprint with ThumbmarkJS for the current page load. Only
 * the hash and the detected browser name/version leave this function; the
 * raw components are dropped here.
 * @returns The collected values, or `null` when ThumbmarkJS produced no
 *   hash or failed. Never rejects.
 */
export async function collectFingerprint(): Promise<CollectedFingerprint | null> {
  try {
    const started = performance.now();
    const result = await getThumbmark({
      ...THUMBMARK_OPTIONS,
      exclude: [...THUMBMARK_OPTIONS.exclude],
    });
    if (typeof result.thumbmark !== 'string' || result.thumbmark === '') {
      return null;
    }
    const browser = field(field(result.components, 'system'), 'browser');
    return {
      fingerprint: result.thumbmark,
      browserName: field(browser, 'name'),
      browserVersion: field(browser, 'version'),
      durationMs: performance.now() - started,
    };
  } catch {
    return null;
  }
}

function browserDeps(): TrackerDeps {
  return {
    optedOut: () =>
      hasOptedOut(
        typeof navigator === 'undefined' ? undefined : navigator,
        typeof window === 'undefined' ? undefined : window,
      ),
    collect: collectFingerprint,
    clientHints: () => ({
      userAgent: navigator.userAgent,
      maxTouchPoints: navigator.maxTouchPoints,
      webdriver: navigator.webdriver,
    }),
    nowSeconds: () => Date.now() / 1000,
    postFingerprint: (body) => sendFingerprint(body),
    postRedirectBeacon: (body) => sendRedirectBeacon(body),
  };
}

/**
 * Creates a tracker. Each instance makes at most one fingerprint attempt and
 * one redirect-beacon attempt; the page uses a single instance.
 * @param overrides Replacements for individual seams (tests).
 * @returns The tracker.
 */
export function createTracker(overrides: Partial<TrackerDeps> = {}): Tracker {
  const deps: TrackerDeps = { ...browserDeps(), ...overrides };
  let fingerprintAttempted = false;
  let beaconAttempted = false;

  return {
    async trackFingerprint(slug) {
      try {
        if (deps.optedOut()) {
          return 'opted_out';
        }
        if (!isValidSlug(slug)) {
          return 'invalid_slug';
        }
        if (fingerprintAttempted) {
          return 'already_sent';
        }
        fingerprintAttempted = true;
        const collected = await deps.collect();
        if (collected === null) {
          return 'no_fingerprint';
        }
        const payload = buildFingerprintPayload(
          slug,
          collected,
          deps.clientHints(),
          deps.nowSeconds(),
        );
        if (payload === null) {
          return 'no_fingerprint';
        }
        return deps.postFingerprint(JSON.stringify(payload))
          ? 'sent'
          : 'not_sent';
      } catch {
        return 'not_sent';
      }
    },

    sendRedirectBeacon(slug) {
      try {
        if (deps.optedOut()) {
          return 'opted_out';
        }
        if (!isValidSlug(slug)) {
          return 'invalid_slug';
        }
        if (beaconAttempted) {
          return 'already_sent';
        }
        beaconAttempted = true;
        const payload = buildRedirectBeaconPayload(slug, deps.nowSeconds());
        return deps.postRedirectBeacon(JSON.stringify(payload))
          ? 'sent'
          : 'not_sent';
      } catch {
        return 'not_sent';
      }
    },
  };
}
