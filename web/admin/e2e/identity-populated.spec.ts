import type {
  APIRequestContext,
  Locator,
  Page,
  Request,
  Response,
} from '@playwright/test';

import { analyticsUrl, API, backend, SKIP_DESCRIPTION, trackingUrl } from './env';
import {
  expect,
  READ_ONLY_NAV_LABELS,
  signInToAnalytics,
  signInToTracking,
  SKIP_SUITE,
  test,
} from './fixtures';
import { expectNoHashAnywhere, leaksOf, watchLeaks } from './leaks';
import {
  BOT_SIGNALS,
  CALM_REFERRER_STORED,
  CALM_SLUG,
  CALM_VISITORS,
  COARSE_NETWORK,
  ensureTrackingData,
  EXPECTED,
  expectNoRawValues,
  fingerprintPost,
  QUIET_SLUG,
  rawValuesIn,
  RISK_SLUG,
  sendTracking,
  SHIFT_FINGERPRINTS,
  storedEvents,
  VM_POST,
  waitForStoredEvents,
} from './tracking';
import {
  createUser,
  recordApiRequests,
  signInAdminApi,
  signInApiAs,
  signInAs,
  type Session,
} from './users';

/**
 * The identity explorer and the tracking-fed figures with REAL data (Task
 * 06.0/05): a backend started with `--fingerprint-tracking-enabled`, real
 * posts to its public tracking endpoints (`tracking.ts`), and the rows its
 * worker wrote, read back through the admin API and the console.
 *
 * Covered, against the real server and in a real browser:
 *
 *  - before any event: tracking is enabled, yet `tracking.available` is
 *    `false` and the lists are empty;
 *  - the three lists with real rows; filters, sorting and paging on them;
 *  - the three record pages; risk as level first and score second; a
 *    client-reported fingerprint labelled as such; signals;
 *  - related sections: requested only when opened, audited, and the way
 *    from a visitor to its fingerprints, to the network, and back;
 *  - `tracking.available`: `true` on the dashboard, the link analytics
 *    list and a link's page of this backend, `false` on a backend
 *    without tracking;
 *  - a read-only user sees no identity data and sends no identity request;
 *  - a post carrying `Sec-GPC: 1` or `DNT: 1` leaves no row;
 *  - no stored digest, `*_hash` key, raw identifier, full peer address or
 *    salt in any API answer or anywhere on a page.
 *
 * Six cases pin defects these tests found in the server, all fixed in
 * task 06.0; each comment states what the server used to answer.
 *
 * Runs on the fifth backend (tracking enabled), which no other spec uses.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const url = trackingUrl;

const LEVEL_LABEL: Readonly<Record<string, string>> = {
  low: 'Low risk',
  medium: 'Medium risk',
  high: 'High risk',
  critical: 'Critical risk',
};

interface Paged<T> {
  items: T[];
  total: number;
  page: number;
  page_size: number;
  tracking?: { available: boolean };
}

interface Visitor {
  id: string;
  primary_fingerprint_id?: string;
  first_seen_at: number;
  last_seen_at: number;
  redirect_count: number;
  known_fingerprint_count: number;
  known_ip_count: number;
  regeneration_attempt_count: number;
  current_risk_score: number;
  current_risk_level: string;
}

interface VisitorDetail extends Visitor {
  related: { fingerprints_total: number; ips_total: number; events_total: number };
}

interface Fingerprint {
  id: string;
  visitor_profile_id?: string;
  provider: string;
  confidence: number;
  first_seen_at: number;
  last_seen_at: number;
  redirect_count: number;
  current_risk_score: number;
  current_risk_level: string;
}

interface FingerprintDetail extends Fingerprint {
  signals?: { name: string; value: string }[];
  risk_reasons: string[];
}

interface Network {
  id: string;
  ip_coarse: string;
  first_seen_at: number;
  last_seen_at: number;
  redirect_count: number;
  current_risk_score: number;
  current_risk_level: string;
}

interface EventRow {
  occurred_at: number;
  slug: string;
  risk_level: string;
  referrer: string;
}

interface LinkFigures {
  slug: string;
  unique_visitors: number;
  unique_fingerprints: number;
  unique_ips: number;
  suspicious_pct: number;
}

interface Overview {
  totals: Record<string, number>;
  series: { suspicious: { bucket_start: number; count: number }[] };
  tracking: { available: boolean };
}

const VISITOR_KEYS = [
  'current_risk_level',
  'current_risk_score',
  'first_seen_at',
  'id',
  'known_fingerprint_count',
  'known_ip_count',
  'last_seen_at',
  'primary_fingerprint_id',
  'redirect_count',
  'regeneration_attempt_count',
];
const FINGERPRINT_KEYS = [
  'confidence',
  'current_risk_level',
  'current_risk_score',
  'first_seen_at',
  'id',
  'last_seen_at',
  'provider',
  'redirect_count',
  'visitor_profile_id',
];
const NETWORK_KEYS = [
  'current_risk_level',
  'current_risk_score',
  'first_seen_at',
  'id',
  'ip_coarse',
  'last_seen_at',
  'redirect_count',
];
/** The eighteen signals the server stores, in the console's order. */
const SIGNAL_LABELS = [
  'Browser family',
  'Browser major version',
  'Operating system family',
  'Device class',
  'Confidence',
  'Bot',
  'Incognito',
  'VPN',
  'Proxy',
  'Tor',
  'Relay',
  'Datacenter',
  'Tampering',
  'Tampering confidence',
  'Anomaly score',
  'Anti-detect browser',
  'Virtual machine',
  'Developer tools',
];
const CLIENT_REPORTED_NOTE =
  /Low-confidence identity: this fingerprint was computed in the visitor's browser and is not verified by the server\./;

function short(id: string): string {
  return `${id.slice(0, 8)}…`;
}

function mainNav(page: Page): Locator {
  return page.getByRole('navigation', { name: 'Main navigation' });
}

/** Resolves with the JSON of the next `200` answer of a path. */
function nextJson<T>(page: Page, path: string): Promise<T> {
  return page
    .waitForResponse(
      (response: Response) =>
        new URL(response.url()).pathname === path && response.status() === 200,
    )
    .then((response) => response.json() as Promise<T>);
}

/** `GET`s a path of an API session and expects `200`. */
async function read<T>(
  api: APIRequestContext,
  path: string,
  target: (path: string) => string = url,
): Promise<T> {
  const response = await api.get(target(`${API}${path}`));
  expect(response.status(), `GET ${path}`).toBe(200);
  return (await response.json()) as T;
}

/** The overview of the last day, as the dashboard asks for it. */
function overviewPath(): string {
  const now = Math.floor(Date.now() / 1000);
  return `/analytics/overview?from=${String(now - 86_400)}&to=${String(now + 3_600)}&bucket=hour`;
}

/** The identity requests among the recorded ones, as `path?query`. */
function identityRequests(requests: readonly Request[]): string[] {
  return requests
    .map((request) => new URL(request.url()))
    .filter(({ pathname }) =>
      /\/(visitor-profiles|fingerprints|ips)(\/|$)/.test(pathname) ||
      /\/analytics\/links\/[^/]+\/visitors$/.test(pathname),
    )
    .map(({ pathname, search }) => `${pathname}${search}`);
}

/**
 * The body rows of a table as `{header: cell text}` records, in order.
 * Sort indicators are dropped from the headers.
 */
function tableRecords(table: Locator): Promise<Record<string, string>[]> {
  return table.evaluate((element) => {
    const text = (node: Element): string =>
      (node.textContent ?? '').replace(/[↕▲▼]/g, '').trim();
    const headers = Array.from(element.querySelectorAll('thead tr > *'), text);
    return Array.from(element.querySelectorAll('tbody tr'), (row) =>
      Object.fromEntries(
        Array.from(row.children, (cell, index) => [
          headers[index] ?? String(index),
          text(cell),
        ]),
      ),
    );
  });
}

function table(page: Page, name: string): Locator {
  return page.getByRole('table', { name, exact: true });
}

function metric(scope: Page | Locator, name: string): Locator {
  return scope.getByRole('group', { name, exact: true });
}

async function expectMetric(
  scope: Page | Locator,
  name: string,
  value: number,
): Promise<void> {
  await expect(metric(scope, name)).toHaveAttribute('data-state', 'value');
  await expect(metric(scope, name).getByTestId('metric-value')).toHaveAttribute(
    'title',
    new Intl.NumberFormat('en-US').format(value),
  );
}

/** A `time` element of this instant (identity timestamps are epoch seconds). */
function timeAt(scope: Page | Locator, epochSeconds: number): Locator {
  return scope.locator(
    `time[datetime="${new Date(epochSeconds * 1000).toISOString()}"]`,
  );
}

/** The disclosure button of a related section. */
function sectionToggle(page: Page, title: string): Locator {
  return page.getByRole('main').getByRole('button', { name: title, exact: true });
}

test.describe('tracking backend before any event', () => {
  test('tracking is enabled but nothing is recorded: available is false and the lists are empty', async ({
    page,
    playwright,
  }) => {
    const session = await signInAdminApi(
      () => playwright.request.newContext(),
      url,
    );
    try {
      test.skip(
        (await storedEvents(session.api)) > 0,
        'the data set is already on the backend',
      );
      // "Available" is "enabled AND at least one row": not yet.
      const overview = await read<Overview>(session.api, overviewPath());
      expect(overview.tracking).toEqual({ available: false });
      const links = await read<Paged<LinkFigures>>(
        session.api,
        '/analytics/links',
      );
      expect(links.tracking).toEqual({ available: false });
      for (const path of ['/visitor-profiles', '/fingerprints', '/ips']) {
        expect(await read<Paged<unknown>>(session.api, path)).toEqual({
          items: [],
          total: 0,
          page: 1,
          page_size: 50,
        });
      }
    } finally {
      await session.api.dispose();
    }

    await signInToTracking(page);
    await expect(metric(page, 'Unique visitor profiles')).toHaveAttribute(
      'data-state',
      'not-collected',
    );
    await page.goto(url('/admin/visitor-profiles'));
    await expect(page.getByText('No visitor profiles to show')).toBeVisible();
  });
});

test.describe('with recorded identity data', () => {
  let newContext: () => Promise<APIRequestContext>;
  let admin: Session;
  let visitors: Visitor[];
  let fingerprints: Fingerprint[];
  let networks: Network[];

  /** The record of the data set a test is about. */
  function shifter(): Visitor {
    const found = visitors.find(
      (visitor) => visitor.known_fingerprint_count === SHIFT_FINGERPRINTS,
    );
    if (found === undefined) {
      throw new Error('the shifter is not in the visitor list');
    }
    return found;
  }

  function fingerprintWithScore(score: number): Fingerprint {
    const found = fingerprints.filter(
      (fingerprint) => fingerprint.current_risk_score === score,
    );
    if (found.length !== 1 || found[0] === undefined) {
      throw new Error(`not exactly one fingerprint with score ${String(score)}`);
    }
    return found[0];
  }

  function network(): Network {
    const [only] = networks;
    if (only === undefined) {
      throw new Error('no network recorded');
    }
    return only;
  }

  test.beforeAll(async ({ playwright }) => {
    if (SKIP_SUITE()) {
      return;
    }
    newContext = () => playwright.request.newContext();
    admin = await signInAdminApi(newContext, url);
    await ensureTrackingData(admin.api);
    visitors = (
      await read<Paged<Visitor>>(admin.api, '/visitor-profiles?page_size=500')
    ).items;
    fingerprints = (
      await read<Paged<Fingerprint>>(admin.api, '/fingerprints?page_size=500')
    ).items;
    networks = (await read<Paged<Network>>(admin.api, '/ips?page_size=500'))
      .items;
  });

  test.afterAll(async () => {
    await admin.api.dispose();
  });

  test.describe('the API', () => {
    test('holds exactly the rows the posts amount to', () => {
      const now = Math.floor(Date.now() / 1000);
      const recent = (seconds: number): boolean =>
        Number.isInteger(seconds) && seconds > now - 3_600 && seconds <= now + 5;
      const countBy = <T,>(rows: T[], key: (row: T) => string) =>
        rows.reduce<Record<string, number>>((counts, row) => {
          counts[key(row)] = (counts[key(row)] ?? 0) + 1;
          return counts;
        }, {});

      // Visitor profiles.
      expect(visitors).toHaveLength(EXPECTED.visitors);
      for (const visitor of visitors) {
        expect(Object.keys(visitor).sort()).toEqual(VISITOR_KEYS);
        expect(visitor.id).toMatch(/^[0-9a-f]{32}$/);
        expect(visitor.primary_fingerprint_id).toMatch(/^[0-9a-f]{32}$/);
        // Epoch seconds, stamped by the server when it stored the event.
        expect(recent(visitor.first_seen_at)).toBe(true);
        expect(recent(visitor.last_seen_at)).toBe(true);
        expect(visitor.last_seen_at).toBeGreaterThanOrEqual(visitor.first_seen_at);
      }
      expect(countBy(visitors, (row) => row.current_risk_level)).toEqual(
        EXPECTED.visitorsByLevel,
      );
      expect(shifter()).toMatchObject(EXPECTED.shifter);
      expect(
        visitors.reduce((sum, visitor) => sum + visitor.redirect_count, 0),
        // Every event but the beacon belongs to a visitor.
      ).toBe(EXPECTED.events - 1);

      // Fingerprints.
      expect(fingerprints).toHaveLength(EXPECTED.fingerprints);
      for (const fingerprint of fingerprints) {
        expect(Object.keys(fingerprint).sort()).toEqual(FINGERPRINT_KEYS);
        expect(fingerprint.id).toMatch(/^[0-9a-f]{32}$/);
        expect(
          visitors.some((visitor) => visitor.id === fingerprint.visitor_profile_id),
        ).toBe(true);
        // The post claimed 0.99: identity the server did not verify is
        // capped, and `noop` carries none.
        expect(fingerprint.confidence).toBe(
          fingerprint.provider === 'noop' ? 0 : 0.5,
        );
        expect(recent(fingerprint.first_seen_at)).toBe(true);
        expect(recent(fingerprint.last_seen_at)).toBe(true);
      }
      expect(countBy(fingerprints, (row) => row.provider)).toEqual(
        EXPECTED.byProvider,
      );
      expect(countBy(fingerprints, (row) => row.current_risk_level)).toEqual(
        EXPECTED.fingerprintsByLevel,
      );
      const ofShifter = fingerprints.filter(
        (fingerprint) => fingerprint.visitor_profile_id === shifter().id,
      );
      expect(
        ofShifter.map((fingerprint) => fingerprint.current_risk_level).sort(),
      ).toEqual([...EXPECTED.shifterLevels].sort());
      // A score of the critical band, a level the server capped.
      expect(fingerprintWithScore(95)).toMatchObject(EXPECTED.bot);
      expect(fingerprintWithScore(40)).toMatchObject(EXPECTED.vm);

      // The one network: coarse, and scored by the last event.
      expect(networks).toHaveLength(EXPECTED.ips);
      expect(Object.keys(network()).sort()).toEqual(NETWORK_KEYS);
      expect(network()).toMatchObject({
        ip_coarse: COARSE_NETWORK,
        redirect_count: EXPECTED.events,
        ...EXPECTED.vm,
      });
    });

    test('a record states its related totals, and the related lists hold them', async () => {
      const detail = await read<VisitorDetail>(
        admin.api,
        `/visitor-profiles/${shifter().id}`,
      );
      expect(detail).toMatchObject(EXPECTED.shifter);
      expect(detail.related).toEqual({
        fingerprints_total: SHIFT_FINGERPRINTS,
        ips_total: 1,
        events_total: SHIFT_FINGERPRINTS,
      });

      const events = await read<Paged<EventRow>>(
        admin.api,
        `/visitor-profiles/${shifter().id}/events`,
      );
      expect(events.total).toBe(SHIFT_FINGERPRINTS);
      for (const event of events.items) {
        expect(Object.keys(event).sort()).toEqual([
          'occurred_at',
          'referrer',
          'risk_level',
          'slug',
        ]);
        expect(event.slug).toBe(RISK_SLUG);
        expect(event.referrer).toBe('');
      }
      expect(events.items.map((event) => event.risk_level).sort()).toEqual(
        [...EXPECTED.shifterLevels].sort(),
      );

      // Each fingerprint after the first was a regeneration: one row,
      // the time alone.
      const critical = fingerprintWithScore(90);
      expect(
        await read<Paged<unknown>>(
          admin.api,
          `/fingerprints/${critical.id}/regenerations`,
        ),
      ).toEqual({
        items: [{ occurred_at: expect.any(Number) }],
        total: 1,
        page: 1,
        page_size: 50,
      });
      expect(
        await read<Paged<{ id: string; ip_coarse: string }>>(
          admin.api,
          `/fingerprints/${critical.id}/ips`,
        ),
      ).toMatchObject({
        items: [{ id: network().id, ip_coarse: COARSE_NETWORK }],
        total: 1,
      });

      // The network: every visitor, every fingerprint, every event; the
      // referrer of the calm visitors reduced to its origin.
      const base = `/ips/${network().id}`;
      expect((await read<Paged<unknown>>(admin.api, `${base}/visitors`)).total).toBe(
        EXPECTED.visitors,
      );
      expect(
        (await read<Paged<unknown>>(admin.api, `${base}/fingerprints`)).total,
      ).toBe(EXPECTED.fingerprints);
      const all = await read<Paged<EventRow>>(
        admin.api,
        `${base}/events?page_size=500`,
      );
      expect(all.total).toBe(EXPECTED.events);
      expect(
        all.items.filter((event) => event.referrer === CALM_REFERRER_STORED),
      ).toHaveLength(CALM_VISITORS);
      expect(
        all.items.filter((event) => event.referrer !== CALM_REFERRER_STORED),
      ).toEqual(
        Array.from({ length: EXPECTED.events - CALM_VISITORS }, () =>
          expect.objectContaining({ referrer: '' }),
        ),
      );
      // Paging a related list.
      const second = await read<Paged<EventRow>>(
        admin.api,
        `${base}/events?page=2&page_size=25`,
      );
      expect(second).toMatchObject({
        total: EXPECTED.events,
        page: 2,
        page_size: 25,
      });
      expect(second.items).toHaveLength(EXPECTED.events - 25);
    });

    test('no answer holds a digest, a *_hash key, a raw identifier or the full peer address', async () => {
      const paths = [
        '/visitor-profiles?page_size=500',
        '/fingerprints?page_size=500',
        '/ips?page_size=500',
        ...visitors.flatMap(({ id }) => [
          `/visitor-profiles/${id}`,
          `/visitor-profiles/${id}/fingerprints`,
          `/visitor-profiles/${id}/ips`,
          `/visitor-profiles/${id}/events`,
        ]),
        ...fingerprints.flatMap(({ id }) => [
          `/fingerprints/${id}`,
          `/fingerprints/${id}/events`,
          `/fingerprints/${id}/ips`,
          `/fingerprints/${id}/regenerations`,
        ]),
        ...networks.flatMap(({ id }) => [
          `/ips/${id}`,
          `/ips/${id}/events?page_size=500`,
          `/ips/${id}/fingerprints?page_size=500`,
          `/ips/${id}/visitors?page_size=500`,
        ]),
        '/analytics/links',
        overviewPath(),
        ...[CALM_SLUG, RISK_SLUG, QUIET_SLUG].flatMap((slug) => [
          `/analytics/links/${slug}`,
          `/analytics/links/${slug}/visitors`,
        ]),
        '/audit-log?page_size=500',
      ];
      const found: string[] = [];
      for (const path of paths) {
        const body = await read<unknown>(admin.api, path);
        found.push(
          ...[...leaksOf(body, []), ...rawValuesIn(body)].map(
            (leak) => `${path}: ${leak}`,
          ),
        );
      }
      expect(found).toEqual([]);
    });

    // Regression (fixed in task 06.0). Before the fix: `fingerprint.get` always answers
    // `"risk_reasons":[]` (identity_commands.cpp writes the literal); the
    // analyzer's reasons are computed by the tracking worker and dropped.
    //   GET /admin/api/v1/fingerprints/{id of the shifter's last fingerprint}
    //   answers  ... "current_risk_score":90,"current_risk_level":"critical",
    //            "risk_reasons":[]
    //   expected "risk_reasons":["bad_bot_detected",
    //            "many_fingerprints_from_same_ip","fingerprint_regeneration_burst"]
    // The console renders reasons as worded badges (unit-tested); with
    // the empty list it says "No risk reasons recorded." under a
    // critical level.
    test('an elevated fingerprint carries the reasons of its score, and the page words them', async ({
      page,
    }) => {
      const critical = fingerprintWithScore(90);
      const detail = await read<FingerprintDetail>(
        admin.api,
        `/fingerprints/${critical.id}`,
      );
      expect([...detail.risk_reasons].sort()).toEqual([
        'bad_bot_detected',
        'fingerprint_regeneration_burst',
        'many_fingerprints_from_same_ip',
      ]);
      const bot = await read<FingerprintDetail>(
        admin.api,
        `/fingerprints/${fingerprintWithScore(95).id}`,
      );
      expect([...bot.risk_reasons].sort()).toEqual([
        'bad_bot_detected',
        'browser_tampering_high_confidence',
        'vpn_proxy_tor_or_relay_detected',
      ]);

      await signInToTracking(page);
      await page.goto(url(`/admin/fingerprints/${critical.id}`));
      const reasons = page
        .getByRole('region', { name: 'Risk' })
        .getByRole('list', { name: 'Risk reasons' });
      await expect(reasons.getByRole('listitem')).toHaveText([
        'Automated browser (bot) reported',
        'Many fingerprints for one visitor',
        'Fingerprint regenerated repeatedly',
      ]);
    });

    // Regression (fixed in task 06.0). Before the fix: the worker adds to a visitor's
    // `known_ip_count` only when the network row itself is new
    // (`delta.known_ip_count = !ip_found`), not when the network is new
    // TO THAT VISITOR. Only the first visitor ever seen from a network
    // counts it.
    //   GET /admin/api/v1/visitor-profiles/{id of the shifter}
    //   answers  "known_ip_count":0, ... "related":{..."ips_total":1...}
    //   expected "known_ip_count":1 (and so for every visitor here)
    // Consequence: `many_ips_for_same_fingerprint` (known IPs >= 5) can
    // hardly ever fire.
    test('every visitor counts the network it was seen from', async () => {
      const detail = await read<VisitorDetail>(
        admin.api,
        `/visitor-profiles/${shifter().id}`,
      );
      expect(detail.known_ip_count).toBe(detail.related.ips_total);
      expect(visitors.map((visitor) => visitor.known_ip_count)).toEqual(
        visitors.map(() => 1),
      );
    });

    // Regression (fixed in task 06.0). Before the fix: the worker appends the full signal set
    // on EVERY event of a fingerprint (`AppendSignal` in a loop, no
    // replace), and `fingerprint.get` returns all of them, unordered.
    //   GET /admin/api/v1/fingerprints/{id of the fingerprint seen twice}
    //   answers  "signals": 36 entries, each name twice
    //   expected "signals": 18 entries, each name once (the latest value)
    // A fingerprint with N events answers 18 x N entries. The console
    // shows an exact repeat once, so the page is not affected.
    test('a fingerprint seen twice lists each signal once', async () => {
      const twice = fingerprints.find(
        (fingerprint) => fingerprint.redirect_count === 2,
      );
      expect(twice).toBeDefined();
      const detail = await read<FingerprintDetail>(
        admin.api,
        `/fingerprints/${twice?.id ?? ''}`,
      );
      expect(detail.signals?.map((signal) => signal.name).sort()).toEqual(
        [...new Set(detail.signals?.map((signal) => signal.name))].sort(),
      );
      expect(detail.signals).toHaveLength(SIGNAL_LABELS.length);
    });
  });

  test.describe('the lists', () => {
    test('show the recorded rows, as the API holds them', async ({ page }) => {
      await signInToTracking(page);
      const log = watchLeaks(page);
      const count = new Intl.NumberFormat('en-US');

      // Visitor profiles.
      const visitorAnswer = nextJson<Paged<Visitor>>(
        page,
        `${API}/visitor-profiles`,
      );
      await mainNav(page).getByRole('link', { name: 'Visitor Profiles' }).click();
      const visitorPage = await visitorAnswer;
      expect(visitorPage.total).toBe(EXPECTED.visitors);
      const visitorTable = table(page, 'Visitor profiles');
      await expect(visitorTable.locator('tbody tr')).toHaveCount(
        EXPECTED.visitors,
      );
      expect(await tableRecords(visitorTable)).toEqual(
        visitorPage.items.map((item) =>
          expect.objectContaining({
            'Visitor profile': expect.stringContaining(short(item.id)),
            'Primary fingerprint': expect.stringContaining(
              short(item.primary_fingerprint_id ?? ''),
            ),
            Redirects: count.format(item.redirect_count),
            Fingerprints: count.format(item.known_fingerprint_count),
            Networks: count.format(item.known_ip_count),
            Regenerations: count.format(item.regeneration_attempt_count),
            Risk: LEVEL_LABEL[item.current_risk_level],
            'Risk score': String(item.current_risk_score),
          }),
        ),
      );
      // The shifter's row: a link to its page, the level, then the score.
      const shifterRow = visitorTable.locator('tbody tr').filter({
        has: page.getByRole('link', {
          name: `Visitor profile ${short(shifter().id)}`,
        }),
      });
      await expect(
        shifterRow.getByRole('link', {
          name: `Visitor profile ${short(shifter().id)}`,
        }),
      ).toHaveAttribute('href', `/admin/visitor-profiles/${shifter().id}`);
      await expect(shifterRow).toContainText('Critical risk');
      await expect(shifterRow.locator('time')).toHaveCount(2);
      // The level's column comes before the score's.
      const headers = Object.keys((await tableRecords(visitorTable))[0] ?? {});
      expect(headers.indexOf('Risk')).toBeGreaterThan(-1);
      expect(headers.indexOf('Risk')).toBeLessThan(headers.indexOf('Risk score'));
      // The full id is not on the page; its short form is.
      await expect(page.getByRole('main')).not.toContainText(shifter().id);

      // Fingerprints.
      const fingerprintAnswer = nextJson<Paged<Fingerprint>>(
        page,
        `${API}/fingerprints`,
      );
      await mainNav(page).getByRole('link', { name: 'Fingerprints' }).click();
      const fingerprintPage = await fingerprintAnswer;
      expect(fingerprintPage.total).toBe(EXPECTED.fingerprints);
      const fingerprintTable = table(page, 'Fingerprints');
      await expect(fingerprintTable.locator('tbody tr')).toHaveCount(
        EXPECTED.fingerprints,
      );
      expect(await tableRecords(fingerprintTable)).toEqual(
        fingerprintPage.items.map((item) =>
          expect.objectContaining({
            Fingerprint: expect.stringContaining(short(item.id)),
            'Visitor profile': expect.stringContaining(
              short(item.visitor_profile_id ?? ''),
            ),
            // Identity computed in the browser says so, in every row.
            Provider:
              item.provider === 'fingerprint_pro'
                ? 'fingerprint_pro'
                : `${item.provider}Client-reported`,
            Confidence: String(item.confidence),
            Redirects: count.format(item.redirect_count),
            Risk: LEVEL_LABEL[item.current_risk_level],
            'Risk score': String(item.current_risk_score),
          }),
        ),
      );

      // IP networks: one row, the coarse network, never an address.
      const networkAnswer = nextJson<Paged<Network>>(page, `${API}/ips`);
      await mainNav(page).getByRole('link', { name: 'IP Addresses' }).click();
      const networkPage = await networkAnswer;
      expect(networkPage.total).toBe(EXPECTED.ips);
      const networkTable = table(page, 'IP networks');
      await expect(networkTable.locator('tbody tr')).toHaveCount(EXPECTED.ips);
      expect(await tableRecords(networkTable)).toEqual([
        expect.objectContaining({
          'Network (coarse)': expect.stringContaining(COARSE_NETWORK),
          Record: expect.stringContaining(short(network().id)),
          Redirects: String(EXPECTED.events),
          Risk: 'Medium risk',
          'Risk score': '40',
        }),
      ]);

      await expect(page.getByRole('main').getByRole('alert')).toHaveCount(0);
      await expectNoHashAnywhere(page, log);
      await expectNoRawValues(page, log);
    });

    test('filter by risk level and provider, alone and together', async ({
      page,
    }) => {
      await signInToTracking(page);
      const requests = recordApiRequests(page);
      const log = watchLeaks(page);

      // Fingerprints, through the controls.
      await page.goto(url('/admin/fingerprints'));
      const rows = table(page, 'Fingerprints').locator('tbody tr');
      await expect(rows).toHaveCount(EXPECTED.fingerprints);
      const filters = page.getByRole('search', { name: 'Fingerprints filters' });

      await filters.getByLabel('Risk level').selectOption('high');
      await expect(rows).toHaveCount(EXPECTED.fingerprintsByLevel.high);
      await expect(rows.filter({ hasText: 'High risk' })).toHaveCount(
        EXPECTED.fingerprintsByLevel.high,
      );
      // The bot is among them: `high`, with a score of the critical band.
      await expect(
        rows.filter({
          has: page.getByRole('link', {
            name: `Fingerprint ${short(fingerprintWithScore(95).id)}`,
          }),
        }),
      ).toHaveCount(1);

      await filters.getByLabel('Provider').selectOption('noop');
      await expect(page.getByText('No matching fingerprints')).toBeVisible();
      expect(Object.fromEntries(new URL(page.url()).searchParams)).toEqual({
        provider: 'noop',
        risk_level: 'high',
      });

      await filters.getByLabel('Risk level').selectOption('');
      await expect(rows).toHaveCount(EXPECTED.byProvider.noop);
      await expect(rows.filter({ hasText: 'noopClient-reported' })).toHaveCount(
        EXPECTED.byProvider.noop,
      );

      await filters.getByLabel('Provider').selectOption('fingerprint_pro');
      await expect(rows).toHaveCount(EXPECTED.byProvider.fingerprint_pro);
      await expect(rows.filter({ hasText: 'Client-reported' })).toHaveCount(0);

      await filters.getByLabel('Provider').selectOption('thumbmark');
      await filters.getByLabel('Risk level').selectOption('critical');
      await expect(rows).toHaveCount(1);
      await expect(
        rows.getByRole('link', {
          name: `Fingerprint ${short(fingerprintWithScore(90).id)}`,
        }),
      ).toBeVisible();
      expect(
        Object.fromEntries(
          new URL(
            requests
              .map((request) => request.url())
              .filter((sent) => new URL(sent).pathname === `${API}/fingerprints`)
              .at(-1) ?? '',
          ).searchParams,
        ),
      ).toEqual({
        page: '1',
        page_size: '50',
        sort_by: 'last_seen_at',
        sort_direction: 'desc',
        provider: 'thumbmark',
        risk_level: 'critical',
      });

      // Visitor profiles and networks, by address.
      for (const level of ['low', 'medium', 'high', 'critical'] as const) {
        await page.goto(url(`/admin/visitor-profiles?risk_level=${level}`));
        const found = table(page, 'Visitor profiles').locator('tbody tr');
        await expect(found).toHaveCount(EXPECTED.visitorsByLevel[level]);
        await expect(found.filter({ hasText: LEVEL_LABEL[level] })).toHaveCount(
          EXPECTED.visitorsByLevel[level],
        );
      }
      await page.goto(url('/admin/ips?risk_level=medium'));
      await expect(table(page, 'IP networks').locator('tbody tr')).toHaveCount(1);
      await page.goto(url('/admin/ips?risk_level=critical'));
      await expect(page.getByText('No matching IP networks')).toBeVisible();

      await expectNoHashAnywhere(page, log);
      await expectNoRawValues(page, log);
    });

    test('sort and page through real rows', async ({ page }) => {
      await signInToTracking(page);
      const requests = recordApiRequests(page);

      // Highest score first: the bot (95, high) before the shifter (90,
      // critical) - the order is the score's, the headline is the level.
      await page.goto(
        url(
          '/admin/visitor-profiles?sort_by=current_risk_score&sort_direction=desc',
        ),
      );
      const visitorTable = table(page, 'Visitor profiles');
      await expect(visitorTable.locator('tbody tr')).toHaveCount(
        EXPECTED.visitors,
      );
      expect((await tableRecords(visitorTable)).slice(0, 4)).toEqual([
        expect.objectContaining({ Risk: 'High risk', 'Risk score': '95' }),
        expect.objectContaining({ Risk: 'Critical risk', 'Risk score': '90' }),
        expect.objectContaining({ Risk: 'Medium risk', 'Risk score': '40' }),
        expect.objectContaining({ Risk: 'Low risk', 'Risk score': '0' }),
      ]);

      // Sorting through a header: the shifter has the most redirects.
      await visitorTable
        .getByRole('columnheader', { name: /Redirects/ })
        .getByRole('button')
        .click();
      await expect
        .poll(() => new URL(page.url()).searchParams.get('sort_by'))
        .toBe('redirect_count');
      const direction = new URL(page.url()).searchParams.get('sort_direction');
      expect(['asc', 'desc']).toContain(direction);
      await expect
        .poll(async () => {
          const records = await tableRecords(visitorTable);
          return (direction === 'desc' ? records.at(0) : records.at(-1))
            ?.Redirects;
        })
        .toBe(String(EXPECTED.shifter.redirect_count));

      // Paging: 38 fingerprints, 25 to a page.
      await page.goto(url('/admin/fingerprints'));
      const fingerprintTable = table(page, 'Fingerprints');
      const rows = fingerprintTable.locator('tbody tr');
      await expect(rows).toHaveCount(EXPECTED.fingerprints);
      const region = page.getByRole('region', { name: 'Fingerprints' });
      await region.getByLabel('Rows per page').selectOption('25');
      await expect(rows).toHaveCount(25);
      const pager = page.getByRole('navigation', {
        name: 'Fingerprints pagination',
      });
      await expect(pager).toContainText('Page 1 of 2');
      const firstPage = (await tableRecords(fingerprintTable)).map(
        (record) => record.Fingerprint,
      );

      await pager.getByRole('button', { name: 'Next' }).click();
      await expect(pager).toContainText('Page 2 of 2');
      await expect(rows).toHaveCount(EXPECTED.fingerprints - 25);
      expect(Object.fromEntries(new URL(page.url()).searchParams)).toEqual({
        page: '2',
        page_size: '25',
      });
      const secondPage = (await tableRecords(fingerprintTable)).map(
        (record) => record.Fingerprint,
      );
      // No row twice, none missing.
      expect(new Set([...firstPage, ...secondPage]).size).toBe(
        EXPECTED.fingerprints,
      );

      // The address reproduces the page.
      await page.reload();
      await expect(pager).toContainText('Page 2 of 2');
      await expect(rows).toHaveCount(EXPECTED.fingerprints - 25);
      expect(
        Object.fromEntries(
          new URL(
            requests
              .map((request) => request.url())
              .filter((sent) => new URL(sent).pathname === `${API}/fingerprints`)
              .at(-1) ?? '',
          ).searchParams,
        ),
      ).toEqual({
        page: '2',
        page_size: '25',
        sort_by: 'last_seen_at',
        sort_direction: 'desc',
      });

      // A page past the end is not an error.
      await pager.getByRole('button', { name: 'First' }).click();
      await expect(pager).toContainText('Page 1 of 2');
      await expect(rows).toHaveCount(25);
    });
  });

  test.describe('the records', () => {
    test('a visitor seen with several fingerprints: its page, and the way to a fingerprint, the network and back', async ({
      page,
    }) => {
      await signInToTracking(page);
      const requests = recordApiRequests(page);
      const log = watchLeaks(page);
      const visitor = shifter();
      const critical = fingerprintWithScore(90);
      const main = page.getByRole('main');

      // From the list, by the row's link.
      await page.goto(url('/admin/visitor-profiles?risk_level=critical'));
      await table(page, 'Visitor profiles')
        .getByRole('link', { name: `Visitor profile ${short(visitor.id)}` })
        .click();
      await expect(page).toHaveURL(url(`/admin/visitor-profiles/${visitor.id}`));
      await expect(
        main.getByRole('heading', {
          level: 1,
          name: `Visitor profile ${short(visitor.id)}`,
        }),
      ).toBeVisible();

      // The stored counters.
      const metrics = main.getByRole('group', {
        name: 'Visitor profile metrics',
      });
      await expectMetric(metrics, 'Redirects', EXPECTED.shifter.redirect_count);
      await expectMetric(
        metrics,
        'Known fingerprints',
        EXPECTED.shifter.known_fingerprint_count,
      );
      await expectMetric(
        metrics,
        'Regeneration attempts',
        EXPECTED.shifter.regeneration_attempt_count,
      );
      const facts = main.getByLabel('Visitor profile details');
      await expect(timeAt(facts, visitor.first_seen_at).first()).toBeVisible();
      await expect(timeAt(facts, visitor.last_seen_at).first()).toBeVisible();
      // Risk: the level first, the score after it.
      await expect(facts.getByRole('group', { name: 'Risk' })).toHaveText(
        'Critical riskScore 90',
      );
      await expect(
        facts.getByRole('link', {
          name: `Fingerprint ${short(visitor.primary_fingerprint_id ?? '')}`,
        }),
      ).toBeVisible();

      // The sections state their totals and have asked for nothing.
      for (const [relation, total] of [
        ['fingerprints', `${String(SHIFT_FINGERPRINTS)} in total`],
        ['ips', '1 in total'],
        ['events', `${String(SHIFT_FINGERPRINTS)} in total`],
      ] as const) {
        await expect(main.locator(`[data-section="${relation}"]`)).toContainText(
          total,
        );
      }
      await page.waitForLoadState('networkidle');
      expect(
        identityRequests(requests).filter((sent) =>
          sent.includes(`/${visitor.id}/`),
        ),
      ).toEqual([]);

      // Its fingerprints: eight, client-reported, the levels they were
      // stored with.
      await sectionToggle(page, 'Fingerprints').click();
      const related = table(page, 'Fingerprints');
      await expect(related.locator('tbody tr')).toHaveCount(SHIFT_FINGERPRINTS);
      const relatedRecords = await tableRecords(related);
      expect(relatedRecords.map((record) => record.Risk).sort()).toEqual(
        EXPECTED.shifterLevels.map((level) => LEVEL_LABEL[level]).sort(),
      );
      for (const record of relatedRecords) {
        expect(record).toMatchObject({
          Provider: 'thumbmarkClient-reported',
          Confidence: '0.5',
        });
      }
      // Its events: the link, the level, no referrer.
      await sectionToggle(page, 'Events').click();
      const events = table(page, 'Events');
      await expect(events.locator('tbody tr')).toHaveCount(SHIFT_FINGERPRINTS);
      await expect(
        events.getByRole('link', { name: `Link ${RISK_SLUG}`, exact: true }),
      ).toHaveCount(SHIFT_FINGERPRINTS);
      await expect(
        events.locator('tbody tr').filter({ hasText: 'Critical risk' }),
      ).toHaveCount(1);

      // On to the fingerprint that tipped it over.
      await related
        .getByRole('link', { name: `Fingerprint ${short(critical.id)}` })
        .click();
      await expect(page).toHaveURL(url(`/admin/fingerprints/${critical.id}`));
      await expect(
        main.getByRole('heading', {
          level: 1,
          name: `Fingerprint ${short(critical.id)}`,
        }),
      ).toBeVisible();
      const details = main.getByLabel('Fingerprint details');
      await expect(details).toContainText('thumbmark');
      await expect(details).toContainText('Client-reported');
      await expect(details.getByText('0.5', { exact: true })).toBeVisible();
      const risk = main.getByRole('region', { name: 'Risk' });
      await expect(risk.getByRole('group', { name: 'Risk' })).toHaveText(
        'Critical riskScore 90',
      );
      // Client-reported identity is never presented as certain.
      await expect(risk.getByRole('note')).toHaveText(CLIENT_REPORTED_NOTE);
      const signals = main.getByRole('region', { name: 'Signals' });
      await expect(signals.getByRole('term')).toHaveText(SIGNAL_LABELS);
      // The flag that was posted reads "Yes"; the others "No".
      await expect(signals.getByRole('definition')).toHaveText([
        'ExampleBrowser',
        '120',
        'ExampleOS',
        'desktop',
        '0.5',
        'Yes',
        ...Array.from({ length: 7 }, () => 'No'),
        '0',
        '0',
        'No',
        'No',
        'No',
      ]);
      // It was a regeneration: one row, the time alone.
      await sectionToggle(page, 'Fingerprint regenerations').click();
      await expect(
        table(page, 'Fingerprint regenerations').locator('tbody tr'),
      ).toHaveCount(1);
      // Back-link to its visitor.
      await expect(
        details.getByRole('link', {
          name: `Visitor profile ${short(visitor.id)}`,
        }),
      ).toHaveAttribute('href', `/admin/visitor-profiles/${visitor.id}`);

      // On to the network.
      await sectionToggle(page, 'IP networks').click();
      const ips = table(page, 'IP networks');
      await expect(ips.locator('tbody tr')).toHaveCount(1);
      await expect(ips).toContainText(COARSE_NETWORK);
      await ips
        .getByRole('link', { name: `IP network ${short(network().id)}` })
        .click();
      await expect(page).toHaveURL(url(`/admin/ips/${network().id}`));
      await expect(
        main.getByRole('heading', {
          level: 1,
          name: `IP network ${short(network().id)}`,
        }),
      ).toBeVisible();
      await expectMetric(
        main.getByRole('group', { name: 'IP network metrics' }),
        'Redirects',
        EXPECTED.events,
      );
      const networkFacts = main.getByLabel('IP network details');
      await expect(networkFacts).toContainText(COARSE_NETWORK);
      await expect(networkFacts.getByRole('group', { name: 'Risk' })).toHaveText(
        'Medium riskScore 40',
      );
      await expect(
        main.getByText(/This is a network, not one visitor.s address/),
      ).toBeVisible();

      // Its visitors: 31, 25 to a page - and back to where we started.
      await sectionToggle(page, 'Visitor profiles').click();
      const seen = table(page, 'Visitor profiles');
      await expect(seen.locator('tbody tr')).toHaveCount(25);
      const pager = page.getByRole('navigation', {
        name: 'Visitor profiles pagination',
      });
      await expect(pager).toContainText('Page 1 of 2');
      const back = seen.getByRole('link', {
        name: `Visitor profile ${short(visitor.id)}`,
      });
      if ((await back.count()) === 0) {
        await pager.getByRole('button', { name: 'Next' }).click();
        await expect(pager).toContainText('Page 2 of 2');
        await expect(seen.locator('tbody tr')).toHaveCount(
          EXPECTED.visitors - 25,
        );
      }
      await back.click();
      await expect(page).toHaveURL(url(`/admin/visitor-profiles/${visitor.id}`));
      await expect(
        main.getByRole('heading', {
          level: 1,
          name: `Visitor profile ${short(visitor.id)}`,
        }),
      ).toBeVisible();

      expect(requests.every((request) => request.method() === 'GET')).toBe(true);
      await expect(main.getByRole('alert')).toHaveCount(0);
      await expectNoHashAnywhere(page, log);
      await expectNoRawValues(page, log);
    });

    test('a score of the critical band under a capped level: the level is the headline', async ({
      page,
    }) => {
      await signInToTracking(page);
      const log = watchLeaks(page);
      const bot = fingerprintWithScore(95);
      const detail = await read<FingerprintDetail>(
        admin.api,
        `/fingerprints/${bot.id}`,
      );
      expect(detail).toMatchObject({
        provider: 'thumbmark',
        confidence: 0.5,
        ...EXPECTED.bot,
      });
      const stored = Object.fromEntries(
        (detail.signals ?? []).map((signal) => [signal.name, signal.value]),
      );
      // Flags are stored as "1" / "0", ratios as short decimals.
      expect(stored).toMatchObject({
        bot: '1',
        vpn: '1',
        tampering: '1',
        tampering_confidence: String(BOT_SIGNALS.tampering_confidence),
        proxy: '0',
        confidence: '0.5',
        browser_major_version: '120',
      });

      await page.goto(url(`/admin/fingerprints/${bot.id}`));
      const main = page.getByRole('main');
      const risk = main.getByRole('region', { name: 'Risk' });
      // "High risk" leads; 95 follows as a plain number - not a
      // percentage, and not turned into "critical" by the console.
      await expect(risk.getByRole('group', { name: 'Risk' })).toHaveText(
        'High riskScore 95',
      );
      await expect(risk).not.toContainText('Critical');
      await expect(risk).not.toContainText('%');
      await expect(risk.getByRole('note')).toHaveText(CLIENT_REPORTED_NOTE);

      const signals = main.getByRole('region', { name: 'Signals' });
      const shown = Object.fromEntries(
        (await signals.getByRole('term').allTextContents()).map(
          (term, index) => [term, index],
        ),
      );
      const values = await signals.getByRole('definition').allTextContents();
      expect(values[shown.Bot ?? -1]).toBe('Yes');
      expect(values[shown.VPN ?? -1]).toBe('Yes');
      expect(values[shown.Tampering ?? -1]).toBe('Yes');
      expect(values[shown['Tampering confidence'] ?? -1]).toBe('0.95');
      expect(values[shown.Proxy ?? -1]).toBe('No');

      await expectNoHashAnywhere(page, log);
      await expectNoRawValues(page, log);
    });

    test('a fingerprint of each provider: only client-reported identity is labelled; a repeat visit repeats no signal', async ({
      page,
    }) => {
      await signInToTracking(page);
      const main = page.getByRole('main');
      const calm = (provider: string): Fingerprint => {
        const found = fingerprints.find(
          (fingerprint) =>
            fingerprint.provider === provider &&
            fingerprint.current_risk_level === 'low' &&
            fingerprint.redirect_count === 1,
        );
        if (found === undefined) {
          throw new Error(`no calm ${provider} fingerprint`);
        }
        return found;
      };

      // `noop`: no confidence at all.
      await page.goto(url(`/admin/fingerprints/${calm('noop').id}`));
      let details = main.getByLabel('Fingerprint details');
      await expect(details).toContainText('noop');
      await expect(details).toContainText('Client-reported');
      await expect(details.getByText('0', { exact: true })).toBeVisible();
      const risk = main.getByRole('region', { name: 'Risk' });
      await expect(risk.getByRole('group', { name: 'Risk' })).toHaveText(
        'Low riskScore 0',
      );
      await expect(risk.getByText('No risk reasons recorded.')).toBeVisible();
      await expect(risk.getByRole('note')).toHaveText(CLIENT_REPORTED_NOTE);
      // It was the visitor's first fingerprint, so no regeneration: a
      // real empty related list.
      await sectionToggle(page, 'Fingerprint regenerations').click();
      await expect(
        main.getByText('No fingerprint regenerations to show'),
      ).toBeVisible();
      await expect(
        main.getByText('The opened sections hold no rows.'),
      ).toBeVisible();

      // `fingerprint_pro`: not labelled by the console.
      await page.goto(url(`/admin/fingerprints/${calm('fingerprint_pro').id}`));
      details = main.getByLabel('Fingerprint details');
      await expect(details).toContainText('fingerprint_pro');
      await expect(details.getByText('0.5', { exact: true })).toBeVisible();
      await expect(main.getByText('Client-reported')).toHaveCount(0);
      await expect(main.getByRole('note')).toHaveCount(0);

      // Seen twice: each signal once on the page.
      const twice = fingerprints.find(
        (fingerprint) => fingerprint.redirect_count === 2,
      );
      expect(twice).toBeDefined();
      await page.goto(url(`/admin/fingerprints/${twice?.id ?? ''}`));
      await expectMetric(
        main.getByRole('group', { name: 'Fingerprint metrics' }),
        'Redirects',
        2,
      );
      const signals = main.getByRole('region', { name: 'Signals' });
      await expect(signals.getByRole('term')).toHaveText(SIGNAL_LABELS);
      // Its events: one with the referrer's origin, one without.
      await sectionToggle(page, 'Events').click();
      const events = table(page, 'Events');
      await expect(events.locator('tbody tr')).toHaveCount(2);
      await expect(
        events.locator('tbody tr').filter({ hasText: CALM_REFERRER_STORED }),
      ).toHaveCount(1);
      await expect(events).not.toContainText('/story');
      await expect(events.getByRole('link', { name: CALM_REFERRER_STORED })).toHaveCount(0);
    });

    for (const kind of [
      {
        name: 'visitor',
        title: 'Visitor profile',
        route: '/admin/visitor-profiles',
        api: `${API}/visitor-profiles`,
        sections: [
          ['fingerprints', 'Fingerprints', SHIFT_FINGERPRINTS],
          ['ips', 'IP networks', 1],
        ],
        id: (): string => shifter().id,
      },
      {
        name: 'fingerprint',
        title: 'Fingerprint',
        route: '/admin/fingerprints',
        api: `${API}/fingerprints`,
        sections: [
          ['events', 'Events', 1],
          ['regenerations', 'Fingerprint regenerations', 1],
        ],
        id: (): string => fingerprintWithScore(90).id,
      },
      {
        name: 'ip',
        title: 'IP network',
        route: '/admin/ips',
        api: `${API}/ips`,
        sections: [
          ['events', 'Events', 25],
          ['fingerprints', 'Fingerprints', 25],
        ],
        id: (): string => network().id,
      },
    ] as const) {
      test(`${kind.title}: a related list is requested only when its section is opened, and that read is on record`, async ({
        page,
      }) => {
        const NOT_LOADED =
          'Not loaded. Open this section to request the list; each request is ' +
          'recorded in the audit log.';
        const id = kind.id();
        const base = `${kind.api}/${id}`;
        const auditRows = async (): Promise<Record<string, unknown>[]> =>
          (
            await read<Paged<Record<string, unknown>>>(
              admin.api,
              `/audit-log?target_id=${id}&action=${kind.name}.related&page_size=500`,
            )
          ).items;
        const before = await auditRows();

        await signInToTracking(page);
        const requests = recordApiRequests(page);
        const log = watchLeaks(page);
        const related = (): string[] =>
          identityRequests(requests).filter((sent) =>
            sent.startsWith(`${base}/`),
          );

        await page.goto(url(`${kind.route}/${id}`));
        const main = page.getByRole('main');
        await expect(
          main.getByRole('heading', {
            level: 1,
            name: `${kind.title} ${short(id)}`,
          }),
        ).toBeVisible();
        await expect(
          main.getByText(
            'Nothing loaded yet: open a section below to add its rows here.',
          ),
        ).toBeVisible();

        // Closed: says so, and pointing at it or focusing it loads nothing.
        for (const [, title] of kind.sections) {
          const toggle = sectionToggle(page, title);
          await expect(toggle).toHaveAttribute('aria-expanded', 'false');
          await toggle.hover();
          await toggle.focus();
        }
        await expect(main.getByText(NOT_LOADED)).toHaveCount(3);
        await page.waitForLoadState('networkidle');
        expect(identityRequests(requests)).toEqual([base]);

        // Opening one section requests that one list, and shows its rows.
        const [first, second] = kind.sections;
        await sectionToggle(page, first[1]).click();
        await expect(table(page, first[1]).locator('tbody tr')).toHaveCount(
          first[2],
        );
        await expect(main.getByText(NOT_LOADED)).toHaveCount(2);
        expect(new URL(page.url()).searchParams.get('open')).toBe(first[0]);
        await page.waitForLoadState('networkidle');
        expect(related()).toEqual([`${base}/${first[0]}?page=1&page_size=25`]);

        // A second one: one more request. Closing the first: none.
        await sectionToggle(page, second[1]).click();
        await expect(table(page, second[1]).locator('tbody tr')).toHaveCount(
          second[2],
        );
        await sectionToggle(page, first[1]).click();
        await expect(main.getByText(NOT_LOADED)).toHaveCount(2);
        await expect
          .poll(() => new URL(page.url()).searchParams.get('open'))
          .toBe(second[0]);
        await page.waitForLoadState('networkidle');
        expect(related()).toEqual([
          `${base}/${first[0]}?page=1&page_size=25`,
          `${base}/${second[0]}?page=1&page_size=25`,
        ]);

        // A reload reproduces exactly what the address says is open.
        const sent = requests.length;
        await page.reload();
        await expect(table(page, second[1]).locator('tbody tr')).toHaveCount(
          second[2],
        );
        await page.waitForLoadState('networkidle');
        expect(identityRequests(requests.slice(sent)).sort()).toEqual(
          [base, `${base}/${second[0]}?page=1&page_size=25`].sort(),
        );
        expect(requests.every((request) => request.method() === 'GET')).toBe(
          true,
        );

        // The server recorded the related reads of this session, naming
        // the id and nothing that was sent with it. Repeats within its
        // audit window share a row, so the three reads above left at
        // least one row and at most three.
        const after = await auditRows();
        const added = after.length - before.length;
        expect(added).toBeGreaterThanOrEqual(1);
        expect(added).toBeLessThanOrEqual(3);
        for (const row of after) {
          expect(row).toEqual({
            occurred_at: expect.any(Number),
            console_user: backend().username,
            transport: 'admin',
            action: `${kind.name}.related`,
            target_type: kind.name,
            target_id: id,
            result: 'ok',
            request_id: expect.stringMatching(/^[0-9a-f]{32}$/),
            fields: [],
            source_present: true,
          });
        }

        expect(
          await page.evaluate(() => ({
            storage: window.localStorage.length + window.sessionStorage.length,
            cookie: document.cookie,
          })),
        ).toEqual({ storage: 0, cookie: '' });
        await expectNoHashAnywhere(page, log);
        await expectNoRawValues(page, log);
      });
    }
  });

  test.describe('tracking-fed figures', () => {
    test('link analytics: measured figures per link, zeros included', async ({
      page,
    }) => {
      const list = await read<Paged<LinkFigures>>(admin.api, '/analytics/links');
      expect(list.tracking).toEqual({ available: true });
      for (const slug of [CALM_SLUG, RISK_SLUG, QUIET_SLUG] as const) {
        const figures = EXPECTED.links[slug];
        expect(list.items.find((item) => item.slug === slug)).toMatchObject(
          figures,
        );
        expect(
          await read<LinkFigures & { tracking: { available: boolean } }>(
            admin.api,
            `/analytics/links/${slug}`,
          ),
        ).toMatchObject({ ...figures, tracking: { available: true } });
      }

      await signInToTracking(page);
      const log = watchLeaks(page);
      await page.goto(url('/admin/analytics/links'));
      const links = table(page, 'Link analytics');
      await expect(links.locator('tbody tr')).toHaveCount(3);
      await expect(page.getByText('Not collected yet')).toHaveCount(0);
      const records = await tableRecords(links);
      for (const slug of [CALM_SLUG, RISK_SLUG, QUIET_SLUG] as const) {
        const expected = EXPECTED.links[slug];
        expect(
          records.find((record) => record['Short code']?.startsWith(slug)),
          slug,
        ).toMatchObject({
          'Unique visitors (in range)': String(expected.unique_visitors),
          'Unique IPs (in range)': String(expected.unique_ips),
          'Unique fingerprints (in range)': String(expected.unique_fingerprints),
          'Suspicious % (in range)': expect.stringMatching(
            new RegExp(`^${String(expected.suspicious_pct)}(\\.0+)?\\s?%$`),
          ),
        });
      }

      // The page of the risky link: the same figures as cards.
      await links.getByRole('link', { name: RISK_SLUG, exact: true }).click();
      await expect(page).toHaveURL(url(`/admin/analytics/links/${RISK_SLUG}`));
      const risky = EXPECTED.links[RISK_SLUG];
      await expectMetric(page, 'Unique visitors', risky.unique_visitors);
      await expectMetric(page, 'Unique fingerprints', risky.unique_fingerprints);
      await expectMetric(page, 'Unique IPs', risky.unique_ips);
      await expectMetric(page, 'Suspicious share (%)', risky.suspicious_pct);
      await expect(page.getByText('Not collected yet')).toHaveCount(0);

      // A link nobody was tracked on: zeros that were measured.
      await page.goto(url(`/admin/analytics/links/${QUIET_SLUG}`));
      for (const name of [
        'Unique visitors',
        'Unique fingerprints',
        'Unique IPs',
        'Suspicious share (%)',
      ]) {
        await expectMetric(page, name, 0);
      }
      await expect(page.getByText('Not collected yet')).toHaveCount(0);

      await expectNoHashAnywhere(page, log);
      await expectNoRawValues(page, log);
    });

    test('the dashboard: tracking is available, the cards are numbers', async ({
      page,
    }) => {
      const answer = nextJson<Overview>(page, `${API}/analytics/overview`);
      await signInToTracking(page);
      const overview = await answer;
      expect(overview.tracking).toEqual({ available: true });
      for (const [name, key] of [
        ['Unique visitor profiles', 'unique_visitor_profiles'],
        ['Unique fingerprints', 'unique_fingerprints'],
        ['Unique IPs', 'unique_ips'],
        ['Suspicious events', 'suspicious_events'],
        ['Bot-like events', 'bot_events'],
        ['Fingerprint regeneration attempts', 'fingerprint_regeneration_attempts'],
      ] as const) {
        // Whatever the server counted, it is shown as a measurement.
        await expectMetric(page, name, overview.totals[key] ?? Number.NaN);
      }
      await expect(page.getByText('Not collected yet')).toHaveCount(0);
      await expect(page.getByText(/This is not a measured zero\./)).toHaveCount(0);
      await expect(page.getByRole('alert')).toHaveCount(0);
    });

    // Regression (fixed in task 06.0). Before the fix: `analytics.overview` still reads its
    // identity totals from stubs (`SqlAdminAnalyticsRepository::
    // distinctIdentityCounts`, `riskCounts`, `suspiciousSeries` return
    // zeros "until Tasks 05.0/06.0"), while `tracking.available` is real.
    //   GET /admin/api/v1/analytics/overview?from=<now-1d>&to=<now+1h>&bucket=hour
    //   answers  "unique_visitor_profiles":0,"unique_fingerprints":0,
    //            "unique_ips":0,"suspicious_events":0,"bot_events":0,
    //            "tampering_events":0,"fingerprint_regeneration_attempts":0,
    //            "series":{...,"suspicious":[]},"tracking":{"available":true}
    //   expected 31 / 38 / 1 / 6 / 2 / 1 / 7 and a non-empty suspicious
    //            series (the per-link route of the same range counts them)
    // The console therefore shows measured zeros on the dashboard.
    test('the dashboard counts the tracked visitors, fingerprints, networks and suspicious events', async ({
      page,
    }) => {
      const overview = await read<Overview>(admin.api, overviewPath());
      expect(overview.totals).toMatchObject({
        unique_visitor_profiles: EXPECTED.visitors,
        unique_fingerprints: EXPECTED.fingerprints,
        unique_ips: EXPECTED.ips,
        // The shifter's last four events, the bot's, the vm's.
        suspicious_events: 6,
        // The shifter's last event and the bot's.
        bot_events: 2,
        tampering_events: 1,
        fingerprint_regeneration_attempts:
          EXPECTED.shifter.regeneration_attempt_count,
      });
      expect(
        overview.series.suspicious.reduce((sum, point) => sum + point.count, 0),
      ).toBe(6);

      await signInToTracking(page);
      await expectMetric(page, 'Unique visitor profiles', EXPECTED.visitors);
      await expectMetric(page, 'Unique fingerprints', EXPECTED.fingerprints);
      await expect(
        page.getByRole('figure', { name: 'Suspicious events over time' }),
      ).toBeVisible();
    });

    // Regression (fixed in task 06.0). Before the fix: the visitors of a link are still a stub
    // (`SqlAdminAnalyticsRepository::linkVisitors` clears the page), while
    // the summary of the same link counts them.
    //   GET /admin/api/v1/analytics/links/trk-risk/visitors
    //   answers  {"items":[],"total":0,"page":1,"page_size":50,
    //            "tracking":{"available":true}}
    //   expected "total":3 and the three visitor profiles of the link
    //            (GET /analytics/links/trk-risk says "unique_visitors":3)
    // The console therefore shows "No visitors recorded for this link"
    // under a summary that counts three.
    test('the visitors of a link are listed, and lead to their profiles', async ({
      page,
    }) => {
      const listed = await read<Paged<{ id?: string; visitor_profile_id?: string }>>(
        admin.api,
        `/analytics/links/${RISK_SLUG}/visitors`,
      );
      expect(listed.tracking).toEqual({ available: true });
      expect(listed.total).toBe(EXPECTED.links[RISK_SLUG].unique_visitors);

      await signInToTracking(page);
      await page.goto(url(`/admin/analytics/links/${RISK_SLUG}`));
      const rows = table(page, 'Visitor profiles').locator('tbody tr');
      await expect(rows).toHaveCount(EXPECTED.links[RISK_SLUG].unique_visitors);
      await rows
        .getByRole('link', { name: `Visitor profile ${short(shifter().id)}` })
        .click();
      await expect(page).toHaveURL(
        url(`/admin/visitor-profiles/${shifter().id}`),
      );
    });

    // Regression (fixed in task 06.0). Before the fix: the per-link tracking figures ignore
    // the requested range (`SqlAdminAnalyticsRepository::perSlugCounts`
    // discards its `range`), although the console labels them "in range".
    //   GET /admin/api/v1/analytics/links/trk-risk?from=<now-40d>&to=<now-34d>
    //   answers  "unique_visitors":3,"unique_fingerprints":10,"unique_ips":1,
    //            "suspicious_pct":60   (all recorded minutes ago)
    //   expected 0 / 0 / 0 / 0 for a range that holds no event; the same
    //            on GET /analytics/links?from=..&to=..
    test('the tracking figures of a link follow the requested range', async () => {
      const now = Math.floor(Date.now() / 1000);
      const past = `from=${String(now - 40 * 86_400)}&to=${String(now - 34 * 86_400)}`;
      expect(
        await read<LinkFigures>(admin.api, `/analytics/links/${RISK_SLUG}?${past}`),
      ).toMatchObject({
        unique_visitors: 0,
        unique_fingerprints: 0,
        unique_ips: 0,
        suspicious_pct: 0,
      });
      const list = await read<Paged<LinkFigures>>(
        admin.api,
        `/analytics/links?${past}`,
      );
      expect(
        list.items.find((item) => item.slug === RISK_SLUG),
      ).toMatchObject({ unique_visitors: 0, unique_fingerprints: 0 });
    });

    test('a backend without tracking says "Not collected yet" for the same figures', async ({
      page,
      playwright,
    }) => {
      const session = await signInAdminApi(
        () => playwright.request.newContext(),
        analyticsUrl,
      );
      let slug: string;
      try {
        const list = await read<Paged<LinkFigures>>(
          session.api,
          '/analytics/links',
          analyticsUrl,
        );
        expect(list.tracking).toEqual({ available: false });
        expect(list.items.length).toBeGreaterThan(0);
        slug = list.items[0]?.slug ?? '';
        expect(
          await read<{ tracking: unknown }>(
            session.api,
            `/analytics/links/${slug}`,
            analyticsUrl,
          ),
        ).toMatchObject({ tracking: { available: false } });
        expect(
          await read<Paged<unknown>>(
            session.api,
            `/analytics/links/${slug}/visitors`,
            analyticsUrl,
          ),
        ).toEqual({
          items: [],
          total: 0,
          page: 1,
          page_size: 50,
          tracking: { available: false },
        });
        expect(
          (await read<Overview>(session.api, overviewPath(), analyticsUrl))
            .tracking,
        ).toEqual({ available: false });
        // Its public listener does not have the tracking routes at all.
        expect(
          await read<Paged<unknown>>(session.api, '/visitor-profiles', analyticsUrl),
        ).toMatchObject({ items: [], total: 0 });
      } finally {
        await session.api.dispose();
      }

      await signInToAnalytics(page);
      await expect(metric(page, 'Unique visitor profiles')).toHaveAttribute(
        'data-state',
        'not-collected',
      );
      await page.goto(analyticsUrl(`/admin/analytics/links/${slug}`));
      for (const name of [
        'Unique visitors',
        'Unique fingerprints',
        'Unique IPs',
        'Suspicious share (%)',
      ]) {
        await expect(metric(page, name)).toHaveAttribute(
          'data-state',
          'not-collected',
        );
      }
      const section = page.getByRole('region', { name: 'Visitor profiles' });
      await expect(section).toContainText('Not collected yet');
      await expect(section.getByRole('table')).toHaveCount(0);
    });
  });

  test.describe('who may see it, and what is never stored', () => {
    test('a read-only user sees no identity data and sends no identity request', async ({
      page,
    }) => {
      const reader = await createUser(admin, url, 'trk-reader');
      const session = await signInApiAs(
        newContext,
        url,
        reader.username,
        reader.passphrase,
      );
      try {
        // The server refuses every identity read of the role, records or not.
        for (const path of [
          '/visitor-profiles',
          `/visitor-profiles/${shifter().id}`,
          `/visitor-profiles/${shifter().id}/fingerprints`,
          '/fingerprints',
          `/fingerprints/${fingerprintWithScore(90).id}`,
          '/ips',
          `/ips/${network().id}`,
          `/ips/${network().id}/visitors`,
          `/analytics/links/${RISK_SLUG}/visitors`,
        ]) {
          const refused = await session.api.get(url(`${API}${path}`));
          expect(refused.status(), path).toBe(403);
          const text = await refused.text();
          expect(JSON.parse(text)).toMatchObject({
            error: { code: 'not_authorized' },
          });
          expect(text).not.toContain(shifter().id);
          expect(text).not.toContain(COARSE_NETWORK);
        }
      } finally {
        await session.api.dispose();
      }

      await signInAs(page, url, reader);
      const requests = recordApiRequests(page);
      const log = watchLeaks(page);
      await expect(mainNav(page).getByRole('link')).toHaveText([
        ...READ_ONLY_NAV_LABELS,
      ]);
      // By address - lists and real records alike: nothing, and no request.
      for (const path of [
        '/admin/visitor-profiles',
        `/admin/visitor-profiles/${shifter().id}?open=fingerprints,ips,events`,
        '/admin/fingerprints?risk_level=critical',
        `/admin/fingerprints/${fingerprintWithScore(90).id}`,
        '/admin/ips',
        `/admin/ips/${network().id}?open=visitors`,
      ]) {
        await page.goto(url(path));
        const main = page.getByRole('main');
        await expect(main.getByText('Not available')).toBeVisible();
        await expect(
          main.getByText('Your role does not include the identity explorer.'),
        ).toBeVisible();
        await expect(main.getByRole('table')).toHaveCount(0);
        await expect(main.getByRole('link')).toHaveCount(0);
        await expect(main).not.toContainText(COARSE_NETWORK);
      }
      // A link's page: the aggregate figures, but no visitor list.
      await page.goto(url(`/admin/analytics/links/${RISK_SLUG}`));
      await expectMetric(
        page,
        'Unique visitors',
        EXPECTED.links[RISK_SLUG].unique_visitors,
      );
      await expect(
        page.getByText(
          'The list of individual visitor profiles is available to administrators only.',
          { exact: false },
        ),
      ).toBeVisible();
      await page.waitForLoadState('networkidle');
      expect(identityRequests(requests)).toEqual([]);
      await expectNoHashAnywhere(page, log);
      await expectNoRawValues(page, log);
    });

    // Last on purpose: it adds one event (see below).
    test('a post carrying Sec-GPC: 1 or DNT: 1 is answered like any other and leaves no row', async () => {
      const before = await storedEvents(admin.api);
      const totals = async (): Promise<number[]> =>
        Promise.all(
          ['/visitor-profiles', '/fingerprints', '/ips'].map(
            async (path) =>
              (await read<Paged<unknown>>(admin.api, path)).total,
          ),
        );
      const totalsBefore = await totals();

      // New visitors, new fingerprints: each would add a row of both.
      for (const [name, headers] of [
        ['gpc', { 'Sec-GPC': '1' }],
        ['dnt', { DNT: '1' }],
        ['both', { 'Sec-GPC': '1', DNT: '1' }],
      ] as const) {
        expect(
          await sendTracking(
            fingerprintPost(RISK_SLUG, name, name, 'thumbmark', {}, headers),
          ),
          `the ${name} post`,
        ).toBe(204);
        expect(
          await sendTracking({
            kind: 'redirect-beacon',
            body: { slug: RISK_SLUG },
            headers,
          }),
          `the ${name} beacon`,
        ).toBe(204);
      }
      // A post for a link that does not exist: accepted, then dropped.
      expect(
        await sendTracking(fingerprintPost('trk-no-such-link', 'lost', 'lost')),
      ).toBe(204);

      // Events are stored in the order they were accepted. One more
      // ordinary event - the vm again, which changes no score and adds no
      // visitor or fingerprint - marks the end: once it is stored,
      // everything sent before it has been handled.
      expect(await sendTracking(VM_POST)).toBe(204);
      await waitForStoredEvents(admin.api, before + 1);

      expect(await totals()).toEqual(totalsBefore);
      expect(await storedEvents(admin.api)).toBe(before + 1);
      const risky = await read<LinkFigures>(
        admin.api,
        `/analytics/links/${RISK_SLUG}`,
      );
      expect(risky).toMatchObject({
        unique_visitors: EXPECTED.links[RISK_SLUG].unique_visitors,
        unique_fingerprints: EXPECTED.links[RISK_SLUG].unique_fingerprints,
      });
      // The network is still scored by a vm event.
      expect(
        (await read<Paged<Network>>(admin.api, '/ips')).items[0],
      ).toMatchObject(EXPECTED.vm);
    });
  });
});
