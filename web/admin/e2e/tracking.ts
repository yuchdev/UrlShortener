import type { APIRequestContext, Page } from '@playwright/test';

import { holdsSecret, reachableStrings } from '../src/test/leakScan';
import { API, trackingPublicUrl, trackingUrl } from './env';
import { expect } from './fixtures';
import type { LeakLog } from './leaks';

/**
 * Real identity data for the populated-data spec (Task 06.0/05): links
 * created through the PUBLIC listener of the tracking backend, tracking
 * events posted to `POST /api/v1/tracking/*` on the same listener, and a
 * wait until the server's worker has written every one of them.
 *
 * **What the server does with a post** (`tracking_ingest_worker.cpp`):
 * the handler answers `204` and enqueues; the worker resolves the slug
 * (an unknown one is dropped), hashes the raw `visitor_id` / `fingerprint`
 * / coarse peer network with the server's salt, finds or creates the
 * visitor, fingerprint and network rows, scores the event from the
 * posted signals and from the visitor's counters AS THEY WERE BEFORE THE
 * EVENT, stores that score and level on all three rows, and appends one
 * event. Events are processed in the order they were accepted, so posts
 * sent one after the other produce a fully determined data set.
 *
 * **The data set** ({@link SEED_POSTS}), 40 events, all from `127.0.0.1`
 * (every row therefore shares the one network `127.0.0.0/24`):
 *
 *  - 28 "calm" visitors, one fingerprint and one event each on
 *    {@link CALM_SLUG}, providers cycling `thumbmark`, `noop`,
 *    `fingerprint_pro`, with a `Referer` that the server reduces to its
 *    origin: all `low`;
 *  - one redirect beacon on {@link CALM_SLUG} (no identity: an event of
 *    the network alone);
 *  - calm visitor 0 once more (its fingerprint then has two events);
 *  - the "shifter": ONE visitor seen with {@link SHIFT_FINGERPRINTS}
 *    fingerprints on {@link RISK_SLUG}. From the second on, each is a
 *    fingerprint regeneration. The fifth event finds three stored
 *    regenerations (`fingerprint_regeneration_burst`, 30: `medium`); the
 *    sixth and seventh also find five stored fingerprints
 *    (`many_fingerprints_from_same_ip`, +20 = 50: `high`); the eighth
 *    adds a reported bot (+40 = 90: `critical`, allowed because two of
 *    its reasons are server-observed);
 *  - the "bot": bot + VPN + tampering at 0.95 = 95 points, yet `high` -
 *    client-reported identity alone never reaches `critical`;
 *  - the "vm": virtual machine + VPN = 40: `medium`. It is the LAST
 *    event, so the network row ends with its score and level.
 *
 * The total stays below 50 on purpose: from 50 stored events of one
 * network on, every further event also scores `high_activity_device`.
 *
 * Raw values (visitor ids, fingerprint values, the referrer's path) all
 * contain {@link RAW_MARKER}, so one search finds any of them wherever it
 * must not be ({@link expectNoRawValues}).
 */

/** Part of every raw identifier and of the referrer path this run posts. */
export const RAW_MARKER = 'e2e-raw-';

/** The loopback peer address of every post; stored coarse only. */
export const RAW_PEER_ADDRESS = '127.0.0.1';

/** The one network every post of a run is attributed to. */
export const COARSE_NETWORK = '127.0.0.0/24';

/** Link of the calm visitors. */
export const CALM_SLUG = 'trk-calm';
/** Link of the shifter, the bot and the vm. */
export const RISK_SLUG = 'trk-risk';
/** A link nobody is tracked on: its tracking figures are measured zeros. */
export const QUIET_SLUG = 'trk-quiet';

const LINKS: readonly (readonly [slug: string, target: string])[] = [
  [CALM_SLUG, 'https://alpha.example.com/tracking/calm'],
  [RISK_SLUG, 'https://alpha.example.com/tracking/risk'],
  [QUIET_SLUG, 'https://alpha.example.com/tracking/quiet'],
];

/** Calm visitors (one fingerprint each). */
export const CALM_VISITORS = 28;
/** Fingerprints the shifter is seen with. */
export const SHIFT_FINGERPRINTS = 8;

/** `Referer` of the calm visitors; only its origin may be stored. */
export const CALM_REFERER = `https://news.example/story/${RAW_MARKER}path?token=${RAW_MARKER}query#frag`;
/** What the server keeps of {@link CALM_REFERER}. */
export const CALM_REFERRER_STORED = 'https://news.example';

const PROVIDERS = ['thumbmark', 'noop', 'fingerprint_pro'] as const;

/** A provider name a tracking post may claim. */
export type Provider = (typeof PROVIDERS)[number];

/** One tracking post. */
export interface TrackingPost {
  /** Which endpoint: the fingerprint post or the identity-less beacon. */
  kind: 'fingerprint' | 'redirect-beacon';
  /** The JSON body. */
  body: Record<string, unknown>;
  /** Extra request headers (`Referer`, `Sec-GPC`, `DNT`). */
  headers?: Record<string, string>;
}

/** Raw visitor id of a named visitor. */
export function rawVisitor(name: string): string {
  return `${RAW_MARKER}visitor-${name}`;
}

/** Raw fingerprint value of a named fingerprint. */
export function rawFingerprint(name: string): string {
  return `${RAW_MARKER}fingerprint-${name}`;
}

/**
 * Builds a fingerprint post the way the public tracker sends one, plus
 * the provider claim and the signals a test wants scored.
 *
 * @param slug The link.
 * @param visitor Name of the visitor ({@link rawVisitor}).
 * @param fingerprint Name of the fingerprint ({@link rawFingerprint}).
 * @param provider The provider claimed.
 * @param signals Signal members, e.g. `{ bot: true }`.
 * @param headers Extra request headers.
 * @returns The post.
 */
export function fingerprintPost(
  slug: string,
  visitor: string,
  fingerprint: string,
  provider: Provider = 'thumbmark',
  signals: Record<string, unknown> = {},
  headers?: Record<string, string>,
): TrackingPost {
  return {
    kind: 'fingerprint',
    body: {
      slug,
      provider,
      visitor_id: rawVisitor(visitor),
      fingerprint: rawFingerprint(fingerprint),
      browser_family: 'ExampleBrowser',
      browser_major_version: 120,
      os_family: 'ExampleOS',
      device_class: 'desktop',
      // Ignored above the provider's ceiling: the server stores 0.5 at most.
      confidence: 0.99,
      // Ignored altogether: the server computes every stored hash.
      fingerprint_hash: 'f'.repeat(64),
      ...signals,
    },
    ...(headers === undefined ? {} : { headers }),
  };
}

/** Provider of calm visitor `index`. */
export function calmProvider(index: number): Provider {
  return PROVIDERS[index % PROVIDERS.length] ?? 'thumbmark';
}

/** Signals of the bot: 40 + 35 + 20 points. */
export const BOT_SIGNALS = {
  bot: true,
  vpn: true,
  tampering: true,
  tampering_confidence: 0.95,
};
/** Signals of the vm: 20 + 20 points. */
export const VM_SIGNALS = { virtual_machine: true, vpn: true };

/** The last post of the data set; repeating it changes no score or level. */
export const VM_POST = fingerprintPost(
  RISK_SLUG,
  'vm',
  'vm',
  'thumbmark',
  VM_SIGNALS,
);

/** Every post of the data set, in the order they are sent. */
export const SEED_POSTS: readonly TrackingPost[] = [
  ...Array.from({ length: CALM_VISITORS }, (_, index) =>
    fingerprintPost(
      CALM_SLUG,
      `calm-${String(index)}`,
      `calm-${String(index)}`,
      calmProvider(index),
      {},
      { Referer: CALM_REFERER },
    ),
  ),
  { kind: 'redirect-beacon', body: { slug: CALM_SLUG } },
  fingerprintPost(CALM_SLUG, 'calm-0', 'calm-0'),
  ...Array.from({ length: SHIFT_FINGERPRINTS }, (_, index) =>
    fingerprintPost(
      RISK_SLUG,
      'shifter',
      `shifter-${String(index)}`,
      'thumbmark',
      index === SHIFT_FINGERPRINTS - 1 ? { bot: true } : {},
    ),
  ),
  fingerprintPost(RISK_SLUG, 'bot', 'bot', 'thumbmark', BOT_SIGNALS),
  VM_POST,
];

function calmWith(provider: Provider): number {
  return Array.from({ length: CALM_VISITORS }, (_, index) =>
    calmProvider(index),
  ).filter((name) => name === provider).length;
}

/**
 * What the data set amounts to, derived from the rules in the module
 * comment. The specs assert these against the API and the pages.
 */
export const EXPECTED = {
  /** Stored events: one per post. */
  events: SEED_POSTS.length,
  /** Visitor profiles: the calm ones, the shifter, the bot, the vm. */
  visitors: CALM_VISITORS + 3,
  /** Fingerprints: one per calm visitor, the shifter's, the bot's, the vm's. */
  fingerprints: CALM_VISITORS + SHIFT_FINGERPRINTS + 2,
  /** Networks: every post comes from loopback. */
  ips: 1,
  /** Fingerprints per provider. */
  byProvider: {
    thumbmark: calmWith('thumbmark') + SHIFT_FINGERPRINTS + 2,
    noop: calmWith('noop'),
    fingerprint_pro: calmWith('fingerprint_pro'),
  },
  /** Fingerprints per risk level. */
  fingerprintsByLevel: {
    low: CALM_VISITORS + 4,
    medium: 2,
    high: 3,
    critical: 1,
  },
  /** Visitor profiles per risk level. */
  visitorsByLevel: { low: CALM_VISITORS, medium: 1, high: 1, critical: 1 },
  /** The shifter's profile after its last event. */
  shifter: {
    redirect_count: SHIFT_FINGERPRINTS,
    known_fingerprint_count: SHIFT_FINGERPRINTS,
    regeneration_attempt_count: SHIFT_FINGERPRINTS - 1,
    current_risk_score: 90,
    current_risk_level: 'critical',
  },
  /** Level of the shifter's events and fingerprints, oldest first. */
  shifterLevels: [
    'low',
    'low',
    'low',
    'low',
    'medium',
    'high',
    'high',
    'critical',
  ],
  /** The bot: a score in the critical band, capped at `high`. */
  bot: { current_risk_score: 95, current_risk_level: 'high' },
  /** The vm, and with it the network row (the vm's event is the last). */
  vm: { current_risk_score: 40, current_risk_level: 'medium' },
  /** Tracking-fed figures of the links. */
  links: {
    [CALM_SLUG]: {
      unique_visitors: CALM_VISITORS,
      unique_fingerprints: CALM_VISITORS,
      unique_ips: 1,
      suspicious_pct: 0,
    },
    [RISK_SLUG]: {
      unique_visitors: 3,
      unique_fingerprints: SHIFT_FINGERPRINTS + 2,
      unique_ips: 1,
      // The shifter's last four events, the bot's and the vm's, of ten.
      suspicious_pct: 60,
    },
    [QUIET_SLUG]: {
      unique_visitors: 0,
      unique_fingerprints: 0,
      unique_ips: 0,
      suspicious_pct: 0,
    },
  },
} as const;

/**
 * Sends one tracking post to the public listener of the tracking backend.
 *
 * @param post The post.
 * @returns The HTTP status (`204` whether the event is kept or dropped).
 */
export async function sendTracking(post: TrackingPost): Promise<number> {
  const response = await fetch(
    trackingPublicUrl(`/api/v1/tracking/${post.kind}`),
    {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', ...post.headers },
      body: JSON.stringify(post.body),
      signal: AbortSignal.timeout(5_000),
    },
  );
  await response.arrayBuffer();
  return response.status;
}

/** A row of `GET /ips`. */
interface NetworkRow {
  id: string;
  ip_coarse: string;
  redirect_count: number;
}

/**
 * The number of tracking events the server has stored: the redirect count
 * of the networks, since every stored event counts on exactly one.
 *
 * @param api A signed-in Admin request context on the tracking backend.
 * @returns The count; `0` when nothing was stored yet.
 */
export async function storedEvents(api: APIRequestContext): Promise<number> {
  const response = await api.get(trackingUrl(`${API}/ips?page_size=500`));
  expect(response.status(), 'GET /ips on the tracking backend').toBe(200);
  const { items } = (await response.json()) as { items: NetworkRow[] };
  return items.reduce((sum, row) => sum + row.redirect_count, 0);
}

/**
 * Waits until the worker has stored `count` events - by polling the admin
 * API, since a tracking post is answered before anything is written.
 *
 * @param api A signed-in Admin request context on the tracking backend.
 * @param count The number of stored events to wait for.
 */
export async function waitForStoredEvents(
  api: APIRequestContext,
  count: number,
): Promise<void> {
  await expect
    .poll(() => storedEvents(api), {
      message: `the tracking worker stored ${String(count)} events`,
      timeout: 20_000,
      intervals: [50, 100, 100, 250],
    })
    .toBe(count);
}

/**
 * Makes sure the tracking backend holds exactly the data set: creates the
 * links through the public listener, sends {@link SEED_POSTS} one after
 * the other and waits until the worker has stored them all. Idempotent:
 * whichever test asks first does the work, later calls only check.
 *
 * @param api A signed-in Admin request context on the tracking backend.
 * @throws When a link is not created, a post is not answered `204`, or
 *   the backend holds part of a data set (an interrupted earlier call).
 */
export async function ensureTrackingData(api: APIRequestContext): Promise<void> {
  const stored = await storedEvents(api);
  if (stored >= EXPECTED.events) {
    return;
  }
  expect(stored, 'the tracking backend holds part of the data set').toBe(0);
  for (const [slug, target] of LINKS) {
    const created = await fetch(trackingPublicUrl('/api/v1/links'), {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ slug, target_url: target }),
      signal: AbortSignal.timeout(5_000),
    });
    await created.arrayBuffer();
    expect(created.status, `create ${slug} on the public listener`).toBe(201);
  }
  for (const post of SEED_POSTS) {
    expect(await sendTracking(post), `POST tracking/${post.kind}`).toBe(204);
  }
  await waitForStoredEvents(api, EXPECTED.events);
}

/**
 * Lists where a parsed API answer repeats a raw value: a posted visitor
 * id, fingerprint value or referrer path ({@link RAW_MARKER}) or the full
 * peer address.
 *
 * @param body A parsed JSON answer.
 * @returns One line per kind of value found; empty when there is none.
 */
export function rawValuesIn(body: unknown): string[] {
  const strings = reachableStrings(body);
  return [RAW_MARKER, RAW_PEER_ADDRESS].filter((raw) =>
    strings.some((text) => holdsSecret(text, raw)),
  );
}

const IDENTITY_PAGE = /^\/admin\/(visitor-profiles|fingerprints|ips)(\/|$)/;
const IDENTITY_ANSWER = new RegExp(
  `^${API}/((visitor-profiles|fingerprints|ips)(/|$)|analytics/links/[^/]+/visitors$)`,
);

/**
 * Asserts that no raw value this run posted reached the page: not in an
 * API answer, a request URL or the console, and not in the document.
 *
 * The full peer address is looked for where identity data is: in the
 * answers of the identity routes and in what an identity page shows.
 * (Elsewhere `127.0.0.1` is simply the origin of the listeners under
 * test - in the address bar, in a link's `short_url`.)
 *
 * The salt needs no search of its own: the harness generates it as 64 hex
 * digits, which `expectNoHashAnywhere` already refuses anywhere.
 *
 * @param page The page to inspect.
 * @param log What `watchLeaks` recorded for it.
 */
export async function expectNoRawValues(page: Page, log: LeakLog): Promise<void> {
  await log.settled();
  const html = await page.content();
  expect(html.includes(RAW_MARKER), 'the document holds a raw value').toBe(
    false,
  );
  if (IDENTITY_PAGE.test(new URL(page.url()).pathname)) {
    expect(
      (await page.getByRole('main').innerText()).includes(RAW_PEER_ADDRESS),
      'the page shows the full peer address',
    ).toBe(false);
  }
  expect(
    log.urls.filter((url) => url.includes(RAW_MARKER)),
    'a request URL holds a raw value',
  ).toEqual([]);
  expect(
    log.console.filter((text) => text.includes(RAW_MARKER)),
    'a raw value was logged to the console',
  ).toEqual([]);
  expect(
    log.bodies
      .filter(
        ([path, text]) =>
          text.includes(RAW_MARKER) ||
          (IDENTITY_ANSWER.test(path) && text.includes(RAW_PEER_ADDRESS)),
      )
      .map(([path]) => path),
    'an API answer repeats a raw value',
  ).toEqual([]);
}
