import { describe, expect, it } from 'vitest';

import { isAnalyticsOverview } from '../../model/analyticsOverview';
import type { AnalyticsOverview } from '../../model/analyticsOverview';
import {
  analyticsOverviewResponse,
  mockAnalytics,
  ZERO_TOTALS,
} from './analyticsOverview';
import {
  ADMIN_IDENTITY,
  MOCK_RETRY_AFTER_SECONDS,
  mockBackend,
  READ_ONLY_IDENTITY,
} from './mockBackend';

/**
 * Keeps the `GET /analytics/overview` mock equal to what the real admin
 * listener answered when its responses were captured (2026-12-02). The same
 * cases run against the real binary in
 * `e2e/analytics-overview-contract.spec.ts`.
 */

const HOUR = 3600;
const DAY = 86_400;
const WEEK = 7 * DAY;
// 2026-12-02T03:18:43Z, a Wednesday.
const NOW = 1_796_181_523;

function ask(query: string): Response {
  return analyticsOverviewResponse(
    new Request(`http://localhost/admin/api/v1/analytics/overview${query}`),
    NOW * 1000,
  );
}

async function overview(query: string): Promise<AnalyticsOverview> {
  const response = ask(query);
  expect(response.status, query).toBe(200);
  const body: unknown = await response.json();
  expect(isAnalyticsOverview(body)).toBe(true);
  return body as AnalyticsOverview;
}

async function expectInvalid(query: string, message: string): Promise<void> {
  const response = ask(query);
  expect(response.status, query).toBe(400);
  const body = (await response.json()) as {
    error: { code: string; message: string; request_id: string };
  };
  expect(body.error.code).toBe('invalid_request');
  expect(body.error.message).toBe(message);
  expect(body.error.request_id).toBe(response.headers.get('X-Request-Id'));
}

function starts(body: AnalyticsOverview): number[] {
  return body.series.redirects.map((point) => point.bucket_start);
}

describe('analytics overview mock: who may ask', () => {
  it('answers 401 not_authenticated without a session', async () => {
    const response = ask('');
    expect(response.status).toBe(401);
    const body = (await response.json()) as { error: { code: string } };
    expect(body.error.code).toBe('not_authenticated');
  });

  it('serves a read-only session like an admin one', async () => {
    mockBackend.signIn(READ_ONLY_IDENTITY);
    expect((await overview('')).totals.redirects).toBeGreaterThan(0);
  });

  it('answers 429 rate_limited with Retry-After while over budget', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockBackend.rateLimitReads(1);
    const response = ask('');
    expect(response.status).toBe(429);
    expect(response.headers.get('Retry-After')).toBe(
      String(MOCK_RETRY_AFTER_SECONDS),
    );
    const body = (await response.json()) as {
      error: { code: string; message: string };
    };
    expect(body.error).toMatchObject({
      code: 'rate_limited',
      message: 'too many requests',
    });
    expect(ask('').status).toBe(200);
  });
});

describe('analytics overview mock: the 200 body', () => {
  it('defaults to the last 24 hours in daily buckets', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const body = await overview('');
    expect(Object.keys(body)).toEqual(['range', 'totals', 'series', 'tracking']);
    expect(body.tracking).toEqual({ available: false });
    expect(body.range).toEqual({ from: NOW - DAY, to: NOW, bucket: 'day' });
    expect(Object.keys(body.totals)).toEqual(Object.keys(ZERO_TOTALS));
    // Two UTC days overlap the last 24 hours.
    expect(starts(body)).toEqual([
      Math.floor((NOW - DAY) / DAY) * DAY,
      Math.floor(NOW / DAY) * DAY,
    ]);
    expect(body.series.suspicious).toEqual([]);
  });

  it.each([
    ['hour', HOUR, 3 * HOUR, 4],
    ['day', DAY, 7 * DAY, 8],
    ['week', WEEK, 30 * DAY, 5],
    ['week', WEEK, 90 * DAY, 13],
  ] as const)(
    'echoes the range and zero-fills %s buckets on the UTC epoch grid',
    async (bucket, step, span, count) => {
      mockBackend.signIn(ADMIN_IDENTITY);
      const from = NOW - span;
      const body = await overview(
        `?from=${String(from)}&to=${String(NOW)}&bucket=${bucket}&timezone=Europe%2FBerlin`,
      );
      expect(body.range).toEqual({ from, to: NOW, bucket });
      const all = starts(body);
      expect(all).toHaveLength(count);
      expect(all[0]).toBe(Math.floor(from / step) * step);
      expect(all[all.length - 1]).toBe(Math.floor(NOW / step) * step);
      expect(all.every((start) => start % step === 0)).toBe(true);
      expect(
        all.every((start, index) => index === 0 || start - step === all[index - 1]),
      ).toBe(true);
    },
  );

  it('serves one bucket for from == to', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const body = await overview(
      `?from=${String(NOW)}&to=${String(NOW)}&bucket=hour`,
    );
    expect(starts(body)).toEqual([Math.floor(NOW / HOUR) * HOUR]);
  });

  it('serves zeros, still zero-filled, for an empty database', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockAnalytics.empty();
    const body = await overview(
      `?from=${String(NOW - 10 * DAY)}&to=${String(NOW)}&bucket=day`,
    );
    expect(body.totals).toEqual(ZERO_TOTALS);
    expect(body.series.redirects).toHaveLength(11);
    expect(body.series.redirects.every((point) => point.count === 0)).toBe(
      true,
    );
    expect(body.series.suspicious).toEqual([]);
  });

  it('accepts exactly 366 days and up to 8,785 hourly points', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const from = NOW - 366 * DAY;
    const body = await overview(
      `?from=${String(from)}&to=${String(NOW)}&bucket=hour`,
    );
    expect(body.series.redirects).toHaveLength(8785);
  });

  it('always reports tracking.available, false unless told otherwise', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    expect((await overview('')).tracking).toEqual({ available: false });
    // An empty database says so too: zero redirects are not "collected".
    mockAnalytics.empty();
    expect((await overview('')).tracking).toEqual({ available: false });
    mockAnalytics.setTracking(true);
    expect((await overview('')).tracking).toEqual({ available: true });
    // A server that predates the field, for the client's fallback only.
    mockAnalytics.setTracking(undefined);
    expect('tracking' in (await overview(''))).toBe(false);
    mockAnalytics.reset();
    expect((await overview('')).tracking).toEqual({ available: false });
  });
});

describe('analytics overview mock: strict query parsing', () => {
  const RANGE = `from=${String(NOW - HOUR)}&to=${String(NOW)}`;

  it('refuses an undeclared or repeated parameter', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    await expectInvalid(`?${RANGE}&page=1`, 'unknown query parameter: page');
    await expectInvalid(`?${RANGE}&tz=utc`, 'unknown query parameter: tz');
    await expectInvalid(
      `?${RANGE}&bucket=hour&bucket=day`,
      'duplicate query parameter: bucket',
    );
  });

  it('wants from and to together, as ordered epoch seconds', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const together = 'from and to must be supplied together';
    await expectInvalid(`?from=${String(NOW)}`, together);
    await expectInvalid(`?to=${String(NOW)}`, together);
    const seconds = 'from and to must be epoch seconds';
    await expectInvalid(`?from=-5&to=${String(NOW)}`, seconds);
    await expectInvalid(`?from=1.5&to=${String(NOW)}`, seconds);
    await expectInvalid(
      `?from=${String(NOW)}&to=${String(NOW - 1)}`,
      'from must not be after to',
    );
  });

  it('refuses a timestamp above 4,000,000,000, before looking at the order', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const max = 4_000_000_000;
    const message = 'from and to must not exceed the maximum epoch';
    await expectInvalid(`?from=${String(max - DAY)}&to=${String(max + 1)}`, message);
    await expectInvalid(`?from=${String(max + 1)}&to=${String(max + 2)}`, message);
    // Reversed as well: the cap is reported, not the order.
    await expectInvalid(`?from=${String(max + 1)}&to=1`, message);
    await expectInvalid('?from=0&to=253402300799', message);
    // The cap itself is accepted.
    const body = await overview(`?from=${String(max - DAY)}&to=${String(max)}`);
    expect(body.range).toEqual({ from: max - DAY, to: max, bucket: 'day' });
  });

  it('caps the span at 366 days, to the second', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const tooLong = 'range must not exceed 366 days';
    await expectInvalid(
      `?from=${String(NOW - 366 * DAY - 1)}&to=${String(NOW)}`,
      tooLong,
    );
    await expectInvalid(
      `?from=${String(NOW - 367 * DAY)}&to=${String(NOW)}`,
      tooLong,
    );
  });

  it('knows hour, day and week only', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    for (const bucket of ['minute', 'HOUR', '', 'month']) {
      await expectInvalid(
        `?${RANGE}&bucket=${bucket}`,
        'bucket must be hour, day or week',
      );
    }
  });

  it('checks the shape of a timezone name, not its existence', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    for (const zone of [
      'UTC',
      'Europe/Berlin',
      'America/Argentina/Buenos_Aires',
      'Etc/GMT+5',
      'America/Port-au-Prince',
      'Mars/Olympus',
    ]) {
      await overview(`?${RANGE}&timezone=${encodeURIComponent(zone)}`);
    }
    for (const zone of ['', 'x'.repeat(65), '/UTC', 'UTC/', 'a b', '../etc']) {
      await expectInvalid(
        `?${RANGE}&timezone=${encodeURIComponent(zone)}`,
        'timezone is not a valid name',
      );
    }
  });
});
