import type { APIResponse } from '@playwright/test';

import { analyticsUrl, API, SKIP_DESCRIPTION } from './env';
import { expect, SKIP_SUITE, test } from './fixtures';
import {
  APP_REFERER,
  CREDENTIAL_REFERRER_STORED,
  ensureViewTraffic,
  expectNoReferrerSecrets,
  HOSTILE_AGENT,
  QUIET_SLUG,
  SITE_REFERRER_STORED,
  signInApi,
  storedReferrer,
  VIEW_DIRECT_COUNT,
  VIEW_HITS,
  VIEW_REFERRERS,
  VIEW_SLUG,
  type ApiSession,
} from './linkTraffic';
import { LINK_PAGE_LINKS } from './seed';
import {
  createUser,
  signInAdminApi,
  signInApiAs,
  type Session,
} from './users';

/**
 * The per-link analytics routes (`analytics.links`, `analytics.link`,
 * `.link_timeseries`, `.link_referrers`, `.link_visitors`, `.link_events`;
 * ADR 0004 §6/§7/§11) as the REAL admin listener answers them, after real
 * redirects through the public listener.
 *
 * `src/model/linkAnalytics.ts`, `src/api/linkAnalyticsSchemas.ts`,
 * `src/hooks/useLinkAnalytics.ts` and the MSW mock
 * `src/test/msw/linkAnalytics.ts` assume exactly these shapes, statuses and
 * messages; if one of these tests fails, the frontend and its mock no
 * longer describe the backend.
 *
 * The visitors route is Admin-only since Task 05.0; the read-only user
 * that proves it is this file's own (`lv-*`, see `users.ts`).
 *
 * No browser: plain HTTP with one signed-in request context for the file.
 * It sends about 80 reads, two thirds of one session's read budget
 * (120 per 60 s).
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const LINKS = `${API}/analytics/links`;
const ISO_SECONDS_Z = /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/;
const HOUR = 3600;

const ROW_KEYS = [
  'created_at',
  'last_redirect',
  'redirects',
  'slug',
  'status',
  'suspicious_pct',
  'unique_fingerprints',
  'unique_ips',
  'unique_visitors',
  'url',
];

interface Row {
  slug: string;
  url: string;
  created_at: string;
  redirects: number;
  unique_visitors: number;
  unique_ips: number;
  unique_fingerprints: number;
  last_redirect: string | null;
  suspicious_pct: number;
  status: string;
}

interface Summary extends Row {
  updated_at: string;
  tracking: { available: boolean };
}

interface EventItem {
  event_id: string;
  occurred_at: number;
  status_code: number;
  domain: string;
  referrer: string;
  user_agent: string;
}

let session: ApiSession;
/** A range that holds every redirect of this run. */
let range = '';
/** A range that ended before the backend was started. */
let earlier = '';

test.beforeAll(async ({ playwright }) => {
  if (SKIP_SUITE()) {
    return;
  }
  session = await signInApi(() => playwright.request.newContext());
  await ensureViewTraffic(session.api);
  const now = Math.floor(Date.now() / 1000);
  range = `from=${String(now - 2 * HOUR)}&to=${String(now + 60)}`;
  earlier = `from=${String(now - 30 * 24 * HOUR)}&to=${String(now - 24 * HOUR)}`;
});

test.afterAll(async () => {
  await session.api.dispose();
});

function get(path: string): Promise<APIResponse> {
  return session.api.get(analyticsUrl(path));
}

async function json<T>(path: string): Promise<T> {
  const response = await get(path);
  expect(response.status(), `GET ${path}`).toBe(200);
  expect(response.headers()['content-type']).toContain('application/json');
  expect(response.headers()['cache-control']).toBe('no-store');
  return (await response.json()) as T;
}

/** Asserts an error answer in the common envelope (plan.md C4). */
async function expectError(
  response: APIResponse,
  status: number,
  code: string,
  message?: string,
): Promise<void> {
  expect(response.status(), response.url()).toBe(status);
  const body = (await response.json()) as {
    error: { code: string; message: string; request_id: string };
  };
  expect(Object.keys(body)).toEqual(['error']);
  expect(Object.keys(body.error).sort()).toEqual([
    'code',
    'message',
    'request_id',
  ]);
  expect(body.error.code).toBe(code);
  if (message !== undefined) {
    expect(body.error.message).toBe(message);
  }
  expect(response.headers()['x-request-id']).toBe(body.error.request_id);
}

async function expectInvalid(path: string, message?: string): Promise<void> {
  await expectError(await get(path), 400, 'invalid_request', message);
}

/** The five routes of one link, for the checks every route shares. */
function routesOf(slug: string): string[] {
  const base = `${LINKS}/${slug}`;
  return [
    base,
    `${base}/timeseries`,
    `${base}/referrers`,
    `${base}/visitors`,
    `${base}/events`,
  ];
}

test.describe('link analytics: common rules', () => {
  test('anonymous is 401 not_authenticated on every route', async ({
    request,
  }) => {
    for (const path of [LINKS, ...routesOf(VIEW_SLUG)]) {
      await expectError(
        await request.get(analyticsUrl(path)),
        401,
        'not_authenticated',
      );
    }
  });

  test('an unknown slug is 404 not_found on every {slug} route', async () => {
    for (const path of routesOf('lnk-nobody')) {
      await expectError(await get(path), 404, 'not_found', 'link not found');
    }
  });

  test('a slug outside the grammar is 400 invalid_request, never a lookup', async () => {
    for (const slug of ['ab', 'a%2Fb', '-abc', 'x'.repeat(65)]) {
      for (const path of routesOf(slug)) {
        await expectInvalid(path, 'invalid slug');
      }
    }
  });

  test('an undeclared or repeated parameter is 400 invalid_request', async () => {
    await expectInvalid(`${LINKS}?bucket=hour`);
    await expectInvalid(`${LINKS}/${VIEW_SLUG}?${range}&bucket=hour`);
    await expectInvalid(`${LINKS}/${VIEW_SLUG}/visitors?${range}`);
    await expectInvalid(`${LINKS}/${VIEW_SLUG}/events?table=links`);
    await expectInvalid(
      `${LINKS}/${VIEW_SLUG}/events?status_code=302&status_code=302`,
      'duplicate query parameter: status_code',
    );
    // Events are newest first; the route has no sort parameter.
    await expectInvalid(
      `${LINKS}/${VIEW_SLUG}/events?sort_by=occurred_at&sort_direction=asc`,
    );
  });

  test('only GET is allowed: 405 with Allow', async () => {
    for (const path of [LINKS, ...routesOf(VIEW_SLUG)]) {
      const response = await session.api.post(analyticsUrl(path), {
        headers: {
          'Content-Type': 'application/json',
          'X-CSRF-Token': session.csrf,
        },
        data: '{}',
      });
      expect(response.status(), `POST ${path}`).toBe(405);
      expect(response.headers().allow).toBe('GET');
    }
  });
});

test.describe('link analytics: list', () => {
  test('the tracking flag sits beside items, never on a row', async () => {
    const body = await json<Record<string, unknown> & { items: Row[] }>(
      `${LINKS}?${range}&page_size=100`,
    );
    expect(Object.keys(body)).toEqual([
      'items',
      'total',
      'page',
      'page_size',
      'tracking',
    ]);
    // Nothing collects tracking data yet (Tasks 05.0 / 06.0).
    expect(body.tracking).toEqual({ available: false });
    expect(body.page).toBe(1);
    expect(body.page_size).toBe(100);

    const slugs = body.items.map((item) => item.slug);
    for (const link of LINK_PAGE_LINKS) {
      expect(slugs).toContain(link.slug);
    }
    for (const item of body.items) {
      expect(Object.keys(item).sort(), item.slug).toEqual(ROW_KEYS);
      expect(item.created_at).toMatch(ISO_SECONDS_Z);
      expect(Number.isInteger(item.redirects) && item.redirects >= 0).toBe(
        true,
      );
      if (item.last_redirect !== null) {
        expect(item.last_redirect).toMatch(ISO_SECONDS_Z);
      }
      expect(typeof item.suspicious_pct).toBe('number');
      expect(item.suspicious_pct).toBeGreaterThanOrEqual(0);
      expect(item.suspicious_pct).toBeLessThanOrEqual(100);
      expect([
        item.unique_visitors,
        item.unique_ips,
        item.unique_fingerprints,
      ]).toEqual([0, 0, 0]);
      expect(item.status).toBe('active');
    }
    // `redirects` / `last_redirect` are the link's lifetime figures: the
    // same numbers its `LinkView` reports at the same moment.
    const row = body.items.find((item) => item.slug === VIEW_SLUG);
    const view = await json<{
      stats: { total_redirects: number; last_accessed_at: string | null };
    }>(`${API}/url-pairs/${VIEW_SLUG}`);
    expect(view.stats.total_redirects).toBe(VIEW_HITS.length);
    expect(view.stats.last_accessed_at).not.toBeNull();
    expect([row?.redirects, row?.last_redirect]).toEqual([
      view.stats.total_redirects,
      view.stats.last_accessed_at,
    ]);
    const quiet = body.items.find((item) => item.slug === QUIET_SLUG);
    expect([quiet?.redirects, quiet?.last_redirect]).toEqual([0, null]);
  });

  test('status follows the link.list enum; all and deleted are admin views', async () => {
    const statusOf = async (status: string): Promise<string[]> => {
      const body = await json<{ items: Row[] }>(
        `${LINKS}?status=${status}&page_size=100`,
      );
      return [...new Set(body.items.map((item) => item.status))].sort();
    };
    expect(await statusOf('active')).toEqual(['active']);
    expect(await statusOf('disabled')).toEqual(['disabled']);
    // The seeded admin holds `url_pairs:write`: both views are served.
    // (A read-only session gets `403 not_authorized` for both: pinned on
    // the real router by `readonly-permissions.spec.ts`.)
    expect(await statusOf('all')).toEqual(['active', 'disabled']);
    expect(await statusOf('deleted')).toEqual([]);
    for (const bad of ['bogus', 'ACTIVE', '']) {
      await expectInvalid(`${LINKS}?status=${bad}`, 'status: not_in_enum');
    }
  });

  test('pages, sorts and filters like the URL-pair list', async () => {
    const sorted = await json<{ items: Row[]; total: number }>(
      `${LINKS}?sort_by=slug&sort_direction=asc&page_size=3&q=lnk-`,
    );
    expect(sorted.total).toBe(LINK_PAGE_LINKS.length);
    expect(sorted.items.map((item) => item.slug)).toEqual(
      LINK_PAGE_LINKS.map((link) => link.slug)
        .sort()
        .slice(0, 3),
    );
    const byCode = await json<{ items: Row[] }>(
      `${LINKS}?short_code=${VIEW_SLUG}`,
    );
    expect(byCode.items.map((item) => item.slug)).toEqual([VIEW_SLUG]);
    const byTag = await json<{ items: Row[] }>(`${LINKS}?tag=detail`);
    expect(byTag.items.map((item) => item.slug)).toEqual([VIEW_SLUG]);

    await expectInvalid(
      `${LINKS}?q=a&short_code=${VIEW_SLUG}`,
      'q has mutually exclusive filter sources',
    );
    await expectInvalid(
      `${LINKS}?sort_by=redirects&sort_direction=desc`,
      'invalid sort_by',
    );
  });
});

test.describe('link analytics: summary', () => {
  test('redirects are counted inside the range; last_redirect is lifetime', async () => {
    const body = await json<Summary>(`${LINKS}/${VIEW_SLUG}?${range}`);
    expect(Object.keys(body).sort()).toEqual(
      [...ROW_KEYS, 'tracking', 'updated_at'].sort(),
    );
    expect(body).toMatchObject({
      slug: VIEW_SLUG,
      url: 'https://alpha.example.com/link-page/view',
      status: 'active',
      redirects: VIEW_HITS.length,
      unique_visitors: 0,
      unique_fingerprints: 0,
      unique_ips: 0,
      suspicious_pct: 0,
      tracking: { available: false },
    });
    expect(body.created_at).toMatch(ISO_SECONDS_Z);
    expect(body.updated_at).toMatch(ISO_SECONDS_Z);
    expect(body.last_redirect).toMatch(ISO_SECONDS_Z);

    // A range before any redirect: zero redirects, the same last redirect.
    const before = await json<Summary>(`${LINKS}/${VIEW_SLUG}?${earlier}`);
    expect(before.redirects).toBe(0);
    expect(before.last_redirect).toBe(body.last_redirect);
    expect(before.tracking).toEqual({ available: false });
  });

  test('a link that was never requested is all zeros with a null last redirect', async () => {
    const body = await json<Summary>(`${LINKS}/${QUIET_SLUG}?${range}`);
    expect(body.redirects).toBe(0);
    expect(body.last_redirect).toBeNull();
    expect(body.tracking).toEqual({ available: false });
  });
});

test.describe('link analytics: time series', () => {
  test('buckets are epoch seconds, zero-filled over the range', async () => {
    const body = await json<{
      buckets: { bucket_start: number; count: number }[];
    }>(`${LINKS}/${VIEW_SLUG}/timeseries?${range}&bucket=hour`);
    expect(Object.keys(body)).toEqual(['buckets']);
    // Two hours and a minute: three or four hour buckets, none missing.
    expect(body.buckets.length).toBeGreaterThanOrEqual(3);
    expect(body.buckets.length).toBeLessThanOrEqual(4);
    body.buckets.forEach((point, index) => {
      expect(Object.keys(point)).toEqual(['bucket_start', 'count']);
      expect(Number.isInteger(point.bucket_start)).toBe(true);
      expect(point.bucket_start % HOUR).toBe(0);
      if (index > 0) {
        expect(point.bucket_start).toBe(
          (body.buckets[index - 1]?.bucket_start ?? 0) + HOUR,
        );
      }
    });
    expect(body.buckets.reduce((sum, point) => sum + point.count, 0)).toBe(
      VIEW_HITS.length,
    );
    expect(body.buckets.some((point) => point.count === 0)).toBe(true);

    await expectInvalid(
      `${LINKS}/${VIEW_SLUG}/timeseries?${range}&bucket=minute`,
      'bucket must be hour, day or week',
    );
  });
});

test.describe('link analytics: referrers', () => {
  test('reduced to the origin: no credentials, path, query or fragment', async () => {
    const response = await get(
      `${LINKS}/${VIEW_SLUG}/referrers?${range}&page_size=100`,
    );
    expect(response.status()).toBe(200);
    const text = await response.text();
    const { items } = JSON.parse(text) as {
      items: { referrer: string; count: number }[];
    };
    const counts = new Map(items.map((item) => [item.referrer, item.count]));
    // `https://user:pw@cred.example/p?token=abc#frag` is exactly this:
    expect(counts.get(CREDENTIAL_REFERRER_STORED)).toBe(1);
    expect(
      items.filter((item) => item.referrer.includes('cred.example')),
    ).toEqual([{ referrer: 'https://cred.example', count: 1 }]);
    // `https://site.example/a` and `https://site.example/b?x=1` are ONE
    // row: the path is not part of a referrer.
    expect(counts.get(SITE_REFERRER_STORED)).toBe(2);
    expect(
      items.filter((item) => item.referrer.includes('site.example')),
    ).toEqual([{ referrer: 'https://site.example', count: 2 }]);
    for (const item of items) {
      // Empty, or exactly `scheme://host[:port]` in lower case.
      expect(item.referrer, item.referrer).toMatch(
        /^$|^https?:\/\/[a-z0-9.-]+(:\d+)?$/,
      );
    }
    expectNoReferrerSecrets(text, 'the referrers answer');
  });

  test('a referrer that is not an http(s) URL counts as direct traffic', async () => {
    const response = await get(
      `${LINKS}/${VIEW_SLUG}/referrers?${range}&page_size=100`,
    );
    expect(response.status()).toBe(200);
    const text = await response.text();
    const { items } = JSON.parse(text) as {
      items: { referrer: string; count: number }[];
    };
    // Two redirects without a `Referer` plus the `android-app://` one.
    expect(APP_REFERER).toBe('android-app://com.example.app');
    expect(VIEW_DIRECT_COUNT).toBe(3);
    expect(items.find((item) => item.referrer === '')?.count).toBe(
      VIEW_DIRECT_COUNT,
    );
    expect(text).not.toContain('android-app');
    expect(text).not.toContain('com.example.app');

    // The same on its event: an empty referrer, nothing of the app id.
    const events = await get(
      `${LINKS}/${VIEW_SLUG}/events?${range}&page_size=100`,
    );
    expect(events.status()).toBe(200);
    const eventsText = await events.text();
    const appEvents = (
      JSON.parse(eventsText) as { items: EventItem[] }
    ).items.filter((item) => item.user_agent === 'E2E-Agent-Five/5.0');
    expect(appEvents.map((item) => item.referrer)).toEqual(['']);
    expect(eventsText).not.toContain('android-app');
    expect(eventsText).not.toContain('com.example.app');
  });

  test('real referrers, most frequent first, with the truncated flag', async () => {
    const body = await json<Record<string, unknown>>(
      `${LINKS}/${VIEW_SLUG}/referrers?${range}&page=1&page_size=25`,
    );
    expect(Object.keys(body)).toEqual([
      'items',
      'total',
      'page',
      'page_size',
      'truncated',
    ]);
    // Direct traffic is the empty string; ties are ordered by referrer.
    expect(body.items).toEqual(VIEW_REFERRERS);
    expect(body.total).toBe(VIEW_REFERRERS.length);
    expect(body.truncated).toBe(false);

    const paged = await json<{ items: unknown[]; total: number }>(
      `${LINKS}/${VIEW_SLUG}/referrers?${range}&page=2&page_size=2`,
    );
    expect(paged.items).toEqual(VIEW_REFERRERS.slice(2, 4));
    expect(paged.total).toBe(VIEW_REFERRERS.length);
  });

  test('none for a link without traffic, and none before the traffic', async () => {
    for (const path of [
      `${LINKS}/${QUIET_SLUG}/referrers?${range}`,
      `${LINKS}/${VIEW_SLUG}/referrers?${earlier}`,
    ]) {
      const body = await json<{ items: unknown[]; total: number }>(path);
      expect(body.items).toEqual([]);
      expect(body.total).toBe(0);
    }
  });
});

test.describe('link analytics: visitors', () => {
  test('empty with tracking.available false; takes no time range', async () => {
    const body = await json<Record<string, unknown>>(
      `${LINKS}/${VIEW_SLUG}/visitors?page=1&page_size=25`,
    );
    // No identity row exists before Task 06.0, so there is no row whose
    // keys could be pinned here: a row names its visitor by the surrogate
    // `visitor_id` (never a hash), which the backend's own tests and the
    // strict `linkVisitorRowSchema` hold.
    expect(body).toEqual({
      items: [],
      total: 0,
      page: 1,
      page_size: 25,
      tracking: { available: false },
    });
    expect(JSON.stringify(body)).not.toMatch(/_hash|[0-9a-f]{64}/i);
    await expectInvalid(
      `${LINKS}/${VIEW_SLUG}/visitors?${range}`,
      'unknown query parameter: from',
    );
  });

  test('Admin-only since Task 05.0: a read-only session is 403 there, and only there', async ({
    playwright,
  }) => {
    const newContext = () => playwright.request.newContext();
    const admin = await signInAdminApi(newContext, analyticsUrl);
    let reader: Session | undefined;
    try {
      const user = await createUser(admin, analyticsUrl, 'lv-reader');
      reader = await signInApiAs(
        newContext,
        analyticsUrl,
        user.username,
        user.passphrase,
      );
      const theirs = reader.api;
      // The visitor list of a link is a visitor traversal.
      for (const query of ['', '?page=1&page_size=25']) {
        const refused = await theirs.get(
          analyticsUrl(`${LINKS}/${VIEW_SLUG}/visitors${query}`),
        );
        await expectError(refused, 403, 'not_authorized', 'permission denied');
      }
      // Malformed requests are refused as malformed, for either role.
      await expectError(
        await theirs.get(analyticsUrl(`${LINKS}/${VIEW_SLUG}/visitors?${range}`)),
        400,
        'invalid_request',
        'unknown query parameter: from',
      );
      // The other four routes of the link stay readable, and the summary
      // carries the aggregate count the role is shown instead.
      for (const path of routesOf(VIEW_SLUG).filter(
        (route) => !route.endsWith('/visitors'),
      )) {
        const served = await theirs.get(
          analyticsUrl(path === `${LINKS}/${VIEW_SLUG}` ? path : `${path}?${range}`),
        );
        expect(served.status(), path).toBe(200);
      }
      const summary = (await (
        await theirs.get(analyticsUrl(`${LINKS}/${VIEW_SLUG}?${range}`))
      ).json()) as Summary;
      expect(summary.unique_visitors).toBe(0);
      // An admin is served.
      expect(
        (
          await admin.api.get(analyticsUrl(`${LINKS}/${VIEW_SLUG}/visitors`))
        ).status(),
      ).toBe(200);
    } finally {
      await reader?.api.dispose();
      await admin.api.dispose();
    }
  });
});

test.describe('link analytics: events', () => {
  test('exactly six keys per event, newest first, no client_id_hash', async () => {
    const response = await get(
      `${LINKS}/${VIEW_SLUG}/events?${range}&page=1&page_size=25`,
    );
    expect(response.status()).toBe(200);
    const text = await response.text();
    expect(text).not.toContain('client_id_hash');
    const body = JSON.parse(text) as Record<string, unknown> & {
      items: EventItem[];
    };
    expect(Object.keys(body)).toEqual(['items', 'total', 'page', 'page_size']);
    expect(body.total).toBe(VIEW_HITS.length);
    expect(body.items).toHaveLength(VIEW_HITS.length);
    const now = Math.floor(Date.now() / 1000);
    body.items.forEach((item, index) => {
      expect(Object.keys(item)).toEqual([
        'event_id',
        'occurred_at',
        'status_code',
        'domain',
        'referrer',
        'user_agent',
      ]);
      expect(typeof item.event_id).toBe('string');
      expect(Number.isInteger(item.occurred_at)).toBe(true);
      expect(item.occurred_at).toBeGreaterThan(now - 2 * HOUR);
      expect(item.occurred_at).toBeLessThanOrEqual(now + 60);
      expect(item.status_code).toBe(302);
      expect(item.domain).toBe('127.0.0.1');
      if (index > 0) {
        expect(item.occurred_at).toBeLessThanOrEqual(
          body.items[index - 1]?.occurred_at ?? 0,
        );
      }
    });
    // The user agent as sent: the hostile one is stored and returned
    // literally (JSON-escaped on the wire, nothing more).
    expect(body.items.map((item) => item.user_agent).sort()).toEqual(
      VIEW_HITS.map((hit) => hit.agent).sort(),
    );
    expect(text).toContain(JSON.stringify(HOSTILE_AGENT));
    // The referrer reduced to its origin, on every event: no credentials,
    // no path, no query string, no fragment; '' when not an http(s) URL.
    expect(body.items.map((item) => item.referrer).sort()).toEqual(
      VIEW_HITS.map(storedReferrer).sort(),
    );
    expect(
      body.items.filter(
        (item) => item.referrer === CREDENTIAL_REFERRER_STORED,
      ),
    ).toHaveLength(1);
    expectNoReferrerSecrets(text, 'the events answer');
  });

  test('status_code filters exactly and is range-checked', async () => {
    const base = `${LINKS}/${VIEW_SLUG}/events?${range}`;
    const redirects = await json<{ total: number }>(`${base}&status_code=302`);
    expect(redirects.total).toBe(VIEW_HITS.length);
    const none = await json<{ items: unknown[]; total: number }>(
      `${base}&status_code=404`,
    );
    expect(none).toMatchObject({ items: [], total: 0 });
    for (const bad of ['99', '600', '30x', '']) {
      await expectInvalid(`${base}&status_code=${bad}`);
    }
  });

  test('events are scoped to the exact slug', async () => {
    // `lnk-view` has events; a link whose slug shares its prefix has none.
    const quiet = await json<{ items: unknown[]; total: number }>(
      `${LINKS}/${QUIET_SLUG}/events?${range}`,
    );
    expect(quiet).toMatchObject({ items: [], total: 0 });
    const paged = await json<{ items: unknown[]; total: number; page: number }>(
      `${LINKS}/${VIEW_SLUG}/events?${range}&page=2&page_size=2`,
    );
    expect(paged.items).toHaveLength(2);
    expect(paged.total).toBe(VIEW_HITS.length);
    expect(paged.page).toBe(2);
  });
});
