import type { APIRequestContext, APIResponse } from '@playwright/test';

import {
  analyticsUrl,
  API,
  backend,
  SKIP_DESCRIPTION,
  traffic,
  type Traffic,
} from './env';
import { expect, SKIP_SUITE, test } from './fixtures';

/**
 * `GET /admin/api/v1/analytics/overview` (-> `analytics.overview`) as the
 * REAL admin listener answers it, pinned against ADR 0004 §6/§7 and the
 * ruled wire format (plan.md C3/C4).
 *
 * `src/model/analyticsOverview.ts`, `src/api/analytics{Api,Schemas}.ts`,
 * `src/hooks/useAnalyticsOverview.ts` and the MSW mock
 * `src/test/msw/analyticsOverview.ts` (with its own
 * `analyticsOverview.test.ts`) assume exactly these statuses, messages and
 * shapes; if one of these tests fails, the frontend and its mock no longer
 * describe the backend.
 *
 * The click events are real: the global setup sent `ANALYTICS_HITS` through
 * the public listener of the analytics backend (see `global-setup.ts`).
 * No browser here: plain HTTP with one signed-in request context.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const OVERVIEW = `${API}/analytics/overview`;
const HOUR = 3600;
const DAY = 86_400;
const WEEK = 7 * DAY;
const STEP = { hour: HOUR, day: DAY, week: WEEK } as const;
type Bucket = keyof typeof STEP;

const TOTAL_KEYS = [
  'redirects',
  'successful_redirects',
  'failed_redirects',
  'active_url_pairs',
  'unique_visitor_profiles',
  'unique_fingerprints',
  'unique_ips',
  'suspicious_events',
  'bot_events',
  'tampering_events',
  'fingerprint_regeneration_attempts',
] as const;
const TRACKING_KEYS = TOTAL_KEYS.slice(4);

interface Point {
  bucket_start: number;
  count: number;
}

interface Overview {
  range: { from: number; to: number; bucket: string };
  totals: Record<(typeof TOTAL_KEYS)[number], number>;
  series: { redirects: Point[]; suspicious: Point[] };
  tracking: { available: boolean };
}

let api: APIRequestContext;
let sent: Traffic;

/** A request context holding a fresh admin session (one login). */
async function signedInContext(playwright: {
  request: { newContext(): Promise<APIRequestContext> };
}): Promise<APIRequestContext> {
  const { username, passphrase } = backend();
  const context = await playwright.request.newContext();
  const login = await context.post(analyticsUrl(`${API}/auth/login`), {
    headers: { 'Content-Type': 'application/json' },
    data: { username, password: passphrase },
  });
  expect(login.status()).toBe(200);
  return context;
}

function get(query = '', context: APIRequestContext = api): Promise<APIResponse> {
  return context.get(
    analyticsUrl(`${OVERVIEW}${query === '' ? '' : `?${query}`}`),
  );
}

function isCount(value: unknown): boolean {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0;
}

/** `GET`s the overview and checks everything every `200` body promises. */
async function overview(query = ''): Promise<Overview> {
  const response = await get(query);
  expect(response.status(), `GET ${OVERVIEW}?${query}`).toBe(200);
  expect(response.headers()['content-type']).toContain('application/json');
  expect(response.headers()['cache-control']).toBe('no-store');
  const body = (await response.json()) as Overview;

  // The documented keys, in order; `tracking` is always there.
  expect(Object.keys(body)).toEqual(['range', 'totals', 'series', 'tracking']);
  expect(Object.keys(body.range)).toEqual(['from', 'to', 'bucket']);
  expect(Object.keys(body.totals)).toEqual([...TOTAL_KEYS]);
  expect(Object.keys(body.series)).toEqual(['redirects', 'suspicious']);

  // Nothing nullable; every number a non-negative integer.
  for (const key of TOTAL_KEYS) {
    expect(isCount(body.totals[key]), `totals.${key}`).toBe(true);
  }
  expect(isCount(body.range.from) && isCount(body.range.to)).toBe(true);
  expect(Object.keys(STEP)).toContain(body.range.bucket);
  for (const series of [body.series.redirects, body.series.suspicious]) {
    expect(Array.isArray(series)).toBe(true);
    for (const point of series) {
      expect(Object.keys(point)).toEqual(['bucket_start', 'count']);
      expect(isCount(point.bucket_start) && isCount(point.count)).toBe(true);
    }
  }

  // `series.redirects` is zero-filled by the server: one point per UTC
  // bucket from the one holding `from` to the one holding `to`, ascending,
  // on the epoch grid (which puts the start of a week on a Thursday).
  const step = STEP[body.range.bucket as Bucket];
  const first = Math.floor(body.range.from / step) * step;
  const last = Math.floor(body.range.to / step) * step;
  expect(body.series.redirects.map((point) => point.bucket_start)).toEqual(
    Array.from(
      { length: (last - first) / step + 1 },
      (_, index) => first + index * step,
    ),
  );
  // The series and the totals count the same events.
  expect(
    body.series.redirects.reduce((sum, point) => sum + point.count, 0),
  ).toBe(body.totals.redirects);
  expect(body.totals.successful_redirects + body.totals.failed_redirects).toBe(
    body.totals.redirects,
  );

  // Tracking is not collected yet, and the body says so explicitly
  // (`available: false`): the seven totals are 0 and the suspicious series
  // is empty. Once tracking writes data the flag turns `true` and these
  // become measurements.
  expect(Object.keys(body.tracking)).toEqual(['available']);
  expect(typeof body.tracking.available).toBe('boolean');
  if (!body.tracking.available) {
    for (const key of TRACKING_KEYS) {
      expect(body.totals[key], `totals.${key}`).toBe(0);
    }
    expect(body.series.suspicious).toEqual([]);
  }
  return body;
}

/** Asserts `400 invalid_request` in the common envelope (C4). */
async function expectInvalid(query: string, message: string): Promise<void> {
  const response = await get(query);
  expect(response.status(), `GET ${OVERVIEW}?${query}`).toBe(400);
  expect(response.headers()['content-type']).toContain('application/json');
  expect(response.headers()['cache-control']).toBe('no-store');
  const body = (await response.json()) as {
    error: { code: string; message: string; request_id: string };
  };
  expect(Object.keys(body)).toEqual(['error']);
  expect(Object.keys(body.error).sort()).toEqual([
    'code',
    'message',
    'request_id',
  ]);
  expect(body.error.code).toBe('invalid_request');
  expect(body.error.message).toBe(message);
  expect(response.headers()['x-request-id']).toBe(body.error.request_id);
}

function range(from: number, to: number, rest = ''): string {
  return `from=${String(from)}&to=${String(to)}${rest}`;
}

test.beforeAll(async ({ playwright }) => {
  sent = traffic();
  api = await signedInContext(playwright);
  // The analytics worker stores click events asynchronously: wait until the
  // redirects of the global setup are all counted.
  await expect
    .poll(
      async () =>
        (await overview(range(sent.from, sent.to, '&bucket=hour'))).totals
          .redirects,
      { timeout: 20_000 },
    )
    .toBe(sent.redirects);
});

test.afterAll(async () => {
  await api.dispose();
});

test.describe('analytics overview: who may ask', () => {
  test('anonymous is 401 not_authenticated', async ({ request }) => {
    const response = await request.get(analyticsUrl(OVERVIEW));
    expect(response.status()).toBe(401);
    const body = (await response.json()) as {
      error: { code: string; request_id: string };
    };
    expect(body.error.code).toBe('not_authenticated');
    expect(body.error.request_id).not.toBe('');
  });
});

test.describe('analytics overview: ranges and buckets', () => {
  test('no parameters: the last 24 hours in daily buckets', async () => {
    const before = Math.floor(Date.now() / 1000);
    const body = await overview();
    const after = Math.floor(Date.now() / 1000);
    expect(body.range.bucket).toBe('day');
    expect(body.range.to).toBeGreaterThanOrEqual(before - 2);
    expect(body.range.to).toBeLessThanOrEqual(after + 2);
    expect(body.range.to - body.range.from).toBe(DAY);
  });

  test('the real redirects are counted, exactly once each', async () => {
    const body = await overview(range(sent.from, sent.to, '&bucket=hour'));
    expect(body.totals.redirects).toBe(sent.redirects);
    expect(body.totals.successful_redirects).toBe(sent.successful);
    expect(body.totals.failed_redirects).toBe(sent.failed);
    // Not scoped to the range; the disabled link is not active.
    expect(body.totals.active_url_pairs).toBe(sent.activeLinks);
  });

  for (const [bucket, span] of [
    ['hour', 3 * HOUR],
    ['day', 7 * DAY],
    ['week', 30 * DAY],
    ['week', 90 * DAY],
  ] as const) {
    test(`an explicit ${String(span / DAY)}-day range by ${bucket} echoes what was sent`, async () => {
      const from = sent.to - span;
      const body = await overview(
        range(from, sent.to, `&bucket=${bucket}&timezone=Europe%2FBerlin`),
      );
      // Exactly the request, not snapped to a bucket edge; no timezone.
      expect(body.range).toEqual({ from, to: sent.to, bucket });
      expect(body.totals.redirects).toBe(sent.redirects);
      // All of today's events sit in the newest bucket.
      const newest = body.series.redirects[body.series.redirects.length - 1];
      expect(newest?.count).toBe(sent.redirects);
    });
  }

  test('bucket defaults to day when only a range is given', async () => {
    const body = await overview(range(sent.to - 3 * DAY, sent.to));
    expect(body.range.bucket).toBe('day');
  });

  test('a range without events is 200 with zeros, still zero-filled', async () => {
    const from = sent.from - 40 * DAY;
    const to = sent.from - 30 * DAY;
    const body = await overview(range(from, to, '&bucket=day&timezone=UTC'));
    expect(body.range).toEqual({ from, to, bucket: 'day' });
    expect(body.totals).toMatchObject({
      redirects: 0,
      successful_redirects: 0,
      failed_redirects: 0,
      active_url_pairs: sent.activeLinks,
    });
    expect(body.series.redirects.length).toBeGreaterThanOrEqual(11);
    expect(body.series.redirects.every((point) => point.count === 0)).toBe(
      true,
    );
  });

  test('both ends are inclusive, to the second', async () => {
    // The whole traffic window, then the second just before it.
    expect(
      (await overview(range(sent.from, sent.to, '&bucket=hour'))).totals
        .redirects,
    ).toBe(sent.redirects);
    expect(
      (await overview(range(sent.from - 100, sent.from - 1, '&bucket=hour')))
        .totals.redirects,
    ).toBe(0);
  });

  test('from == to is one bucket', async () => {
    const instant = sent.from - 10 * DAY;
    const body = await overview(range(instant, instant, '&bucket=day'));
    expect(body.range).toEqual({ from: instant, to: instant, bucket: 'day' });
    expect(body.series.redirects).toEqual([
      { bucket_start: Math.floor(instant / DAY) * DAY, count: 0 },
    ]);
  });

  test('366 days are accepted, by day and (8,785 points) by hour', async () => {
    const from = sent.to - 366 * DAY;
    const daily = await overview(range(from, sent.to, '&bucket=day'));
    expect(daily.series.redirects).toHaveLength(367);
    expect(daily.totals.redirects).toBe(sent.redirects);
    const hourly = await overview(range(from, sent.to, '&bucket=hour'));
    expect(hourly.series.redirects).toHaveLength(8785);
  });

  test('a timestamp above 4,000,000,000 is refused, before the order is looked at', async () => {
    const max = 4_000_000_000;
    const message = 'from and to must not exceed the maximum epoch';
    await expectInvalid(range(max - DAY, max + 1), message);
    await expectInvalid(range(max + 1, max + 2), message);
    await expectInvalid(range(max + 1, 1), message);
    await expectInvalid(range(0, 253_402_300_799), message);
    // The cap itself is a valid instant.
    const body = await overview(range(max - DAY, max));
    expect(body.range).toEqual({ from: max - DAY, to: max, bucket: 'day' });
    expect(body.totals.redirects).toBe(0);
  });

  test('one second over 366 days, and 367 days, are refused', async () => {
    const message = 'range must not exceed 366 days';
    await expectInvalid(range(sent.to - 366 * DAY - 1, sent.to), message);
    await expectInvalid(
      range(sent.to - 367 * DAY, sent.to, '&bucket=week'),
      message,
    );
  });

  test('slug narrows the redirect numbers (not used by the dashboard)', async () => {
    const body = await overview(
      range(sent.from, sent.to, '&bucket=hour&slug=ovw-a'),
    );
    expect(body.totals.redirects).toBe(sent.bySlug['ovw-a']);
    expect(body.totals.failed_redirects).toBe(0);
  });
});

test.describe('analytics overview: strict query parsing', () => {
  test('bucket is hour, day or week - no minute, no other spelling', async () => {
    for (const bucket of ['minute', 'HOUR', '', 'month']) {
      await expectInvalid(
        range(sent.from, sent.to, `&bucket=${bucket}`),
        'bucket must be hour, day or week',
      );
    }
  });

  test('an undeclared parameter is refused, list and UI names included', async () => {
    for (const name of ['page', 'page_size', 'sort_by', 'tz', 'range', 'q']) {
      await expectInvalid(
        range(sent.from, sent.to, `&${name}=1`),
        `unknown query parameter: ${name}`,
      );
    }
  });

  test('a duplicate parameter is refused', async () => {
    await expectInvalid(
      range(sent.from, sent.to, '&bucket=hour&bucket=day'),
      'duplicate query parameter: bucket',
    );
  });

  test('from and to come together, as ordered epoch seconds', async () => {
    const together = 'from and to must be supplied together';
    await expectInvalid(`from=${String(sent.from)}`, together);
    await expectInvalid(`to=${String(sent.to)}`, together);
    const seconds = 'from and to must be epoch seconds';
    await expectInvalid(`from=-5&to=${String(sent.to)}`, seconds);
    await expectInvalid(`from=1.5&to=${String(sent.to)}`, seconds);
    await expectInvalid(`from=2026-12-01&to=${String(sent.to)}`, seconds);
    await expectInvalid(
      range(sent.to, sent.from),
      'from must not be after to',
    );
  });

  test('timezone is checked for shape only; bucketing stays UTC', async () => {
    const utc = await overview(range(sent.to - 7 * DAY, sent.to, '&bucket=day'));
    for (const zone of [
      'UTC',
      'Europe/Berlin',
      'Asia/Kolkata',
      'America/Argentina/Buenos_Aires',
      'Etc/GMT+5',
      'America/Port-au-Prince',
      // Well-formed but not a zone: accepted, as the name is not looked up.
      'Mars/Olympus',
    ]) {
      const body = await overview(
        range(
          sent.to - 7 * DAY,
          sent.to,
          `&bucket=day&timezone=${encodeURIComponent(zone)}`,
        ),
      );
      expect(body.series, zone).toEqual(utc.series);
    }
    for (const zone of ['', 'x'.repeat(65), '/UTC', 'UTC/', 'a b', '../etc']) {
      await expectInvalid(
        range(
          sent.from,
          sent.to,
          `&timezone=${encodeURIComponent(zone)}`,
        ),
        'timezone is not a valid name',
      );
    }
  });

  test('exactly what the SPA sends is accepted', async () => {
    const query = new URLSearchParams({
      from: String(sent.to - DAY),
      to: String(sent.to),
      bucket: 'hour',
      timezone: Intl.DateTimeFormat().resolvedOptions().timeZone,
    });
    const body = await overview(query.toString());
    expect(body.range.bucket).toBe('hour');
  });
});

test.describe('analytics overview: request budget', () => {
  test('a spent session budget is 429 rate_limited with Retry-After; other sessions are unaffected', async ({
    playwright,
  }) => {
    test.setTimeout(60_000);
    // A session of its own, so that the budget of the shared one survives.
    const burner = await signedInContext(playwright);
    try {
      let limited: APIResponse | null = null;
      // Default budget: 120 requests per 60 s per session.
      for (let attempt = 0; attempt < 200 && limited === null; attempt += 1) {
        const response = await get('', burner);
        if (response.status() === 429) {
          limited = response;
        } else {
          expect(response.status()).toBe(200);
        }
      }
      if (limited === null) {
        throw new Error('the listener never throttled the session');
      }
      const retryAfter = limited.headers()['retry-after'] ?? '';
      expect(retryAfter).toMatch(/^\d+$/);
      expect(Number(retryAfter)).toBeGreaterThan(0);
      expect(Number(retryAfter)).toBeLessThanOrEqual(60);
      expect(limited.headers()['cache-control']).toBe('no-store');
      const body = (await limited.json()) as {
        error: { code: string; message: string; request_id: string };
      };
      expect(Object.keys(body)).toEqual(['error']);
      expect(body.error.code).toBe('rate_limited');
      expect(body.error.message).toBe('too many requests');
      expect(limited.headers()['x-request-id']).toBe(body.error.request_id);
      // The budget is counted before the query is parsed.
      expect((await get('bucket=minute', burner)).status()).toBe(429);
    } finally {
      await burner.dispose();
    }
    expect((await get()).status()).toBe(200);
  });
});
