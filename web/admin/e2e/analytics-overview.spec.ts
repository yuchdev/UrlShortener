import type { BrowserContext, Locator, Page } from '@playwright/test';

import {
  analyticsUrl,
  API,
  backend,
  SKIP_DESCRIPTION,
  traffic,
  type Traffic,
} from './env';
import { expect, signInToAnalytics, SKIP_SUITE, test } from './fixtures';

/**
 * The dashboard and the analytics overview page in a real browser against
 * the REAL backend, fed by real redirects: the global setup requested
 * `ANALYTICS_HITS` on the public listener of the analytics backend, and the
 * pages must show exactly what `GET /analytics/overview` reports for them.
 *
 * The served SPA is the release build (`dist/`), so the development-only
 * Zod validation is not in play: what protects the pages from a malformed
 * body here is the structural guard that ships in every build.
 *
 * The file signs in once and shares that session's cookie (to spare the
 * login throttle); the one test that spends a session's request budget on
 * purpose signs in through the UI and gets a session of its own.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const OVERVIEW = `${API}/analytics/overview`;
const DASHBOARD = '/admin/dashboard';
const OVERVIEW_PAGE = '/admin/analytics/overview';
const DAY = 86_400;
/** The only parameters the SPA may send (the route refuses any other). */
const SENT_PARAMETERS = ['bucket', 'from', 'timezone', 'to'];

const TRACKING_KEYS = [
  'unique_visitor_profiles',
  'unique_fingerprints',
  'unique_ips',
  'suspicious_events',
  'bot_events',
  'tampering_events',
  'fingerprint_regeneration_attempts',
] as const;

/** Tracking-fed cards of the dashboard (it has no "Tampering events"). */
const DASHBOARD_TRACKING_CARDS = [
  'Unique visitor profiles',
  'Unique fingerprints',
  'Unique IPs',
  'Suspicious events',
  'Bot-like events',
  'Fingerprint regeneration attempts',
];

interface Point {
  bucket_start: number;
  count: number;
}

interface Overview {
  range: { from: number; to: number; bucket: string };
  totals: Record<string, number>;
  series: { redirects: Point[]; suspicious: Point[] };
  tracking?: { available: boolean };
}

type Cookies = Awaited<ReturnType<BrowserContext['cookies']>>;

let sessionCookies: Cookies = [];
let sent: Traffic;

test.beforeAll(async ({ browser }) => {
  if (SKIP_SUITE()) {
    return;
  }
  sent = traffic();
  const { username, passphrase } = backend();
  const context = await browser.newContext();
  try {
    const login = await context.request.post(
      analyticsUrl(`${API}/auth/login`),
      {
        headers: { 'Content-Type': 'application/json' },
        data: { username, password: passphrase },
      },
    );
    expect(login.status()).toBe(200);
    sessionCookies = await context.cookies();
    // The analytics worker stores click events asynchronously: wait until
    // every redirect of the global setup is counted.
    await expect
      .poll(
        async () => {
          const response = await context.request.get(
            analyticsUrl(
              `${OVERVIEW}?from=${String(sent.from)}&to=${String(sent.to)}`,
            ),
          );
          return ((await response.json()) as Overview).totals.redirects;
        },
        { timeout: 20_000 },
      )
      .toBe(sent.redirects);
  } finally {
    await context.close();
  }
});

/** Undeclared or repeated parameters seen on overview requests of a test. */
let wireViolations: string[] = [];

test.beforeEach(() => {
  wireViolations = [];
});

test.afterEach(() => {
  expect(
    wireViolations,
    'overview requests must carry exactly from, to, bucket and timezone',
  ).toEqual([]);
});

function isOverviewUrl(url: URL): boolean {
  return url.pathname === OVERVIEW;
}

/** What a page asked the overview route and what it was told. */
interface Exchange {
  /** Query parameters of every request, oldest first. */
  requests: Record<string, string>[];
  /** Body of every `200` answer, oldest first. */
  bodies: Overview[];
}

function watchOverview(page: Page): Exchange {
  const exchange: Exchange = { requests: [], bodies: [] };
  page.on('request', (request) => {
    const url = new URL(request.url());
    if (url.pathname !== OVERVIEW) {
      return;
    }
    const names = [...url.searchParams.keys()];
    if ([...names].sort().join() !== SENT_PARAMETERS.join()) {
      wireViolations.push(url.search);
    }
    exchange.requests.push(Object.fromEntries(url.searchParams));
  });
  page.on('response', (response) => {
    if (
      new URL(response.url()).pathname === OVERVIEW &&
      response.status() === 200
    ) {
      void response.json().then(
        (body) => {
          exchange.bodies.push(body as Overview);
        },
        () => undefined,
      );
    }
  });
  return exchange;
}

/** Waits until answer number `count` is in and on screen; returns it. */
async function settled(
  page: Page,
  exchange: Exchange,
  count: number,
): Promise<Overview> {
  await expect
    .poll(() => [exchange.requests.length, exchange.bodies.length])
    .toEqual([count, count]);
  await expect(page.getByTestId('overview-range')).toBeVisible();
  await expect(page.getByRole('status', { name: 'Updating analytics' })).toHaveCount(0);
  const body = exchange.bodies[count - 1];
  if (body === undefined) {
    throw new Error('no overview answer');
  }
  return body;
}

/** Opens a page of the analytics backend as the signed-in admin. */
async function open(
  page: Page,
  context: BrowserContext,
  path: string,
): Promise<Exchange> {
  await context.addCookies(sessionCookies);
  const exchange = watchOverview(page);
  await page.goto(analyticsUrl(path));
  return exchange;
}

function lastRequest(exchange: Exchange): Record<string, string> {
  return exchange.requests[exchange.requests.length - 1] ?? {};
}

function spanOf(request: Record<string, string>): number {
  return Number(request.to) - Number(request.from);
}

function searchOf(page: Page): Record<string, string> {
  return Object.fromEntries(new URL(page.url()).searchParams);
}

async function expectSearch(
  page: Page,
  expected: Record<string, string>,
): Promise<void> {
  await expect.poll(() => searchOf(page)).toEqual(expected);
}

const countFormat = new Intl.NumberFormat('en-US');

function card(page: Page, name: string): Locator {
  return page.getByRole('group', { name, exact: true });
}

/** Asserts a metric card shows this number (its exact figure). */
async function expectMetric(
  page: Page,
  name: string,
  value: number | undefined,
): Promise<void> {
  await expect(card(page, name).getByTestId('metric-value')).toHaveAttribute(
    'title',
    countFormat.format(value ?? Number.NaN),
  );
}

function redirectsFigure(page: Page): Locator {
  return page.getByRole('figure', { name: 'Redirects over time' });
}

/**
 * The "Show data table" toggle of the redirects chart. It sits in the card
 * header, next to the figure it controls (`aria-controls`), not inside it.
 */
function redirectsTableToggle(page: Page): Locator {
  return page
    .locator('section, div')
    .filter({ has: page.getByRole('heading', { name: 'Redirects over time' }) })
    .last()
    .getByRole('button', { name: 'Show data table' });
}

/** Moves the pointer across a chart canvas, scrolling it into view. */
async function hoverAcross(canvas: Locator): Promise<void> {
  await canvas.scrollIntoViewIfNeeded();
  const box = await canvas.boundingBox();
  if (box === null) {
    throw new Error('the chart canvas has no box');
  }
  for (const fraction of [0.2, 0.5, 0.8, 0.95]) {
    await canvas.hover({
      position: { x: box.width * fraction, y: box.height * 0.5 },
    });
  }
}

/** Number of pixels of a canvas that are not fully transparent. */
function paintedPixels(canvas: Locator): Promise<number> {
  return canvas.evaluate((element) => {
    const context = (element as HTMLCanvasElement).getContext('2d');
    if (context === null) {
      return -1;
    }
    const { data } = context.getImageData(
      0,
      0,
      (element as HTMLCanvasElement).width,
      (element as HTMLCanvasElement).height,
    );
    let painted = 0;
    for (let index = 3; index < data.length; index += 4) {
      if (data[index] !== 0) {
        painted += 1;
      }
    }
    return painted;
  });
}

/**
 * The UI rule for tracking-fed numbers, restated: `tracking.available`,
 * which the server always sends, decides alone. The inference (zeros next
 * to redirects mean "not collected") is the client's fallback for a body
 * without the key, reachable here only through a rewritten response.
 */
function trackingCollected(body: Overview): boolean {
  if (body.tracking !== undefined) {
    return body.tracking.available;
  }
  return (
    body.totals.redirects === 0 ||
    TRACKING_KEYS.some((key) => (body.totals[key] ?? 0) > 0) ||
    body.series.suspicious.some((point) => point.count > 0)
  );
}

async function expectNotCollected(page: Page, names: string[]): Promise<void> {
  for (const name of names) {
    await expect(card(page, name)).toHaveAttribute(
      'data-state',
      'not-collected',
    );
    await expect(card(page, name).getByText('Not collected yet')).toBeVisible();
    await expect(card(page, name).getByTestId('metric-value')).toHaveCount(0);
  }
}

function isoDay(epochSeconds: number): string {
  return new Date(epochSeconds * 1000).toISOString().slice(0, 10);
}

test.describe('dashboard: real redirects', () => {
  test('shows the redirect totals of the API and a painted chart', async ({
    page,
    context,
  }) => {
    const exchange = await open(page, context, DASHBOARD);
    const body = await settled(page, exchange, 1);

    // The API counted exactly the redirects that were sent...
    expect(body.totals).toMatchObject({
      redirects: sent.redirects,
      successful_redirects: sent.successful,
      failed_redirects: sent.failed,
      active_url_pairs: sent.activeLinks,
    });
    // ...and the cards show exactly the API's numbers.
    await expectMetric(page, 'Total redirects', sent.redirects);
    await expectMetric(page, 'Successful redirects', sent.successful);
    await expectMetric(page, 'Failed redirects', sent.failed);
    await expectMetric(page, 'Active URL pairs', sent.activeLinks);
    await expect(page.getByRole('alert')).toHaveCount(0);

    // The chart is really drawn: its canvas holds painted pixels.
    const canvas = redirectsFigure(page).locator('canvas');
    await expect(canvas).toBeVisible();
    await expect.poll(() => paintedPixels(canvas)).toBeGreaterThan(200);
    await expect(redirectsFigure(page)).toHaveAccessibleDescription(
      new RegExp(`Redirects: ${String(sent.redirects)} in total, peak `),
    );
  });

  test('the accessible data table holds exactly the series of the API', async ({
    page,
    context,
  }) => {
    const exchange = await open(page, context, `${DASHBOARD}?tz=utc`);
    const body = await settled(page, exchange, 1);
    const series = body.series.redirects;
    // Last 24 hours by hour: 25 buckets overlap, zero-filled by the server.
    expect(body.range.bucket).toBe('hour');
    expect(series).toHaveLength(25);

    const figure = redirectsFigure(page);
    const table = figure.getByRole('table', {
      name: 'Redirects over time: data',
    });
    // Present for assistive technology before it is shown.
    await expect(table.locator('tbody tr')).toHaveCount(series.length);
    await redirectsTableToggle(page).click();
    await expect(table).toBeVisible();
    await expect(table.locator('thead th')).toHaveText(['Hour', 'Redirects']);
    await expect(table.locator('tbody td')).toHaveText(
      series.map((point) => countFormat.format(point.count)),
    );
    // Row headers are the bucket starts, in order, in UTC (formatted by
    // the browser, as the page does).
    const labels = await page.evaluate((starts) => {
      const format = new Intl.DateTimeFormat(undefined, {
        year: 'numeric',
        month: 'short',
        day: '2-digit',
        hour: '2-digit',
        minute: '2-digit',
        hourCycle: 'h23',
        timeZoneName: 'short',
        timeZone: 'UTC',
      });
      return starts.map((start) => format.format(new Date(start * 1000)));
    }, series.map((point) => point.bucket_start));
    await expect(table.locator('tbody th')).toHaveText(labels);
    expect(series.reduce((sum, point) => sum + point.count, 0)).toBe(
      sent.redirects,
    );
  });

  test('tracking-fed cards and the suspicious chart say "Not collected yet"', async ({
    page,
    context,
  }) => {
    const exchange = await open(page, context, DASHBOARD);
    const body = await settled(page, exchange, 1);
    // The server always states it, and nothing is collected yet.
    expect(body.tracking).toEqual({ available: false });
    expect(trackingCollected(body)).toBe(false);

    await expectNotCollected(page, DASHBOARD_TRACKING_CARDS);
    await expect(
      page.getByRole('figure', { name: 'Suspicious events over time' }),
    ).toHaveCount(0);
    await expect(page.getByText(/This is not a measured zero\./)).toBeVisible();
    // Redirect numbers are measured, and shown as numbers.
    await expect(card(page, 'Total redirects')).toHaveAttribute(
      'data-state',
      'value',
    );
  });

  test('a range with no events shows the zero state, not an error', async ({
    page,
    context,
  }) => {
    const from = isoDay(sent.from - 40 * DAY);
    const to = isoDay(sent.from - 34 * DAY);
    const exchange = await open(
      page,
      context,
      `${DASHBOARD}?range=custom&from=${from}&to=${to}&tz=utc`,
    );
    const body = await settled(page, exchange, 1);
    expect(lastRequest(exchange)).toEqual({
      from: String(Date.parse(`${from}T00:00:00Z`) / 1000),
      to: String(Date.parse(`${to}T00:00:00Z`) / 1000 + DAY - 1),
      bucket: 'day',
      timezone: 'UTC',
    });
    // The server still sends one zero bucket per day.
    expect(body.series.redirects).toHaveLength(7);
    expect(body.totals.redirects).toBe(0);

    await expectMetric(page, 'Total redirects', 0);
    await expectMetric(page, 'Successful redirects', 0);
    await expectMetric(page, 'Failed redirects', 0);
    // Not scoped to the range.
    await expectMetric(page, 'Active URL pairs', sent.activeLinks);
    await expect(page.getByText('No redirects in this range')).toBeVisible();
    await expect(redirectsFigure(page)).toHaveCount(0);
    await expect(page.locator('canvas')).toHaveCount(0);
    await expect(page.getByRole('alert')).toHaveCount(0);

    // The server says `tracking.available: false`, so even without a
    // single redirect the tracking cards read "Not collected yet", never a
    // measured 0 (inferring from the numbers used to show zeros here).
    expect(body.tracking).toEqual({ available: false });
    await expectNotCollected(page, DASHBOARD_TRACKING_CARDS);
    await expect(
      page.getByText('No suspicious events in this range'),
    ).toHaveCount(0);
  });
});

test.describe('dashboard: the tracking.available flag', () => {
  // `true` is covered without rewriting anything, on the backend that
  // has tracking enabled and real data: `identity-populated.spec.ts`,
  // "the dashboard: tracking is available, the cards are numbers".

  /** Serves the real answer with `tracking.available` set. */
  async function withTracking(page: Page, available: boolean): Promise<void> {
    await page.route(isOverviewUrl, async (route) => {
      const response = await route.fetch();
      const body = (await response.json()) as Overview;
      await route.fulfill({
        response,
        json: { ...body, tracking: { available } },
      });
    });
  }

  test('false: "Not collected yet" even for a range without redirects', async ({
    page,
    context,
  }) => {
    await withTracking(page, false);
    const from = isoDay(sent.from - 40 * DAY);
    const to = isoDay(sent.from - 34 * DAY);
    const exchange = await open(
      page,
      context,
      `${DASHBOARD}?range=custom&from=${from}&to=${to}&tz=utc`,
    );
    const body = await settled(page, exchange, 1);
    expect(body.tracking).toEqual({ available: false });
    expect(body.totals.redirects).toBe(0);

    await expectNotCollected(page, DASHBOARD_TRACKING_CARDS);
    await expectMetric(page, 'Total redirects', 0);
    await expect(page.getByText(/This is not a measured zero\./)).toBeVisible();
    await expect(page.getByRole('alert')).toHaveCount(0);
  });
});

test.describe('dashboard: range, bucket and timezone', () => {
  test('each change updates the URL and sends exactly the declared parameters', async ({
    page,
    context,
  }) => {
    const exchange = await open(page, context, DASHBOARD);
    await settled(page, exchange, 1);
    const zone = await page.evaluate(
      () => new Intl.DateTimeFormat().resolvedOptions().timeZone,
    );
    // Default: the last 24 hours by hour, in the browser's zone.
    expect(Object.keys(lastRequest(exchange)).sort()).toEqual(SENT_PARAMETERS);
    expect(lastRequest(exchange)).toMatchObject({
      bucket: 'hour',
      timezone: zone,
    });
    expect(spanOf(lastRequest(exchange))).toBe(DAY);
    expect(searchOf(page)).toEqual({});

    // Range (top bar).
    await page.getByRole('combobox', { name: 'Time range' }).selectOption('7d');
    await expectSearch(page, { range: '7d' });
    let body = await settled(page, exchange, 2);
    expect(lastRequest(exchange)).toMatchObject({
      bucket: 'day',
      timezone: zone,
    });
    expect(spanOf(lastRequest(exchange))).toBe(7 * DAY);
    // The server applied exactly what was sent.
    expect(body.range).toEqual({
      from: Number(lastRequest(exchange).from),
      to: Number(lastRequest(exchange).to),
      bucket: 'day',
    });
    await expect(page.getByTestId('overview-range')).toContainText(
      'daily buckets',
    );

    // Bucket (page).
    await page
      .getByRole('combobox', { name: 'Bucket', exact: true })
      .selectOption('week');
    await expectSearch(page, { range: '7d', bucket: 'week' });
    body = await settled(page, exchange, 3);
    expect(lastRequest(exchange).bucket).toBe('week');
    expect(body.range.bucket).toBe('week');
    await expect(page.getByTestId('overview-range')).toContainText(
      'weekly buckets',
    );

    // Timezone (top bar): the wire still carries UTC epoch seconds.
    await page
      .getByRole('combobox', { name: 'Timezone', exact: true })
      .selectOption('utc');
    await expectSearch(page, { range: '7d', bucket: 'week', tz: 'utc' });
    await settled(page, exchange, 4);
    expect(lastRequest(exchange)).toMatchObject({
      bucket: 'week',
      timezone: 'UTC',
    });

    // A custom range of whole UTC days ending today.
    const from = isoDay(sent.to - 2 * DAY);
    const to = isoDay(sent.to);
    const form = page.getByRole('form', { name: 'Date range' });
    await form
      .getByRole('combobox', { name: 'Range', exact: true })
      .selectOption('custom');
    await form.getByLabel('From').fill(from);
    await form.getByLabel('To', { exact: true }).fill(to);
    await form.getByRole('button', { name: 'Apply range' }).click();
    await expectSearch(page, { range: 'custom', from, to, tz: 'utc' });
    body = await settled(page, exchange, 5);
    expect(lastRequest(exchange)).toEqual({
      from: String(Date.parse(`${from}T00:00:00Z`) / 1000),
      to: String(Date.parse(`${to}T00:00:00Z`) / 1000 + DAY - 1),
      bucket: 'day',
      timezone: 'UTC',
    });
    expect(body.series.redirects).toHaveLength(3);
    await expectMetric(page, 'Total redirects', sent.redirects);

    // Five selections, five requests, every one answered 200.
    expect(exchange.requests).toHaveLength(5);
    expect(exchange.bodies).toHaveLength(5);
    await expect(page.getByRole('alert')).toHaveCount(0);
  });

  test('a long range disables the hour bucket and never asks for it', async ({
    page,
    context,
  }) => {
    const exchange = await open(
      page,
      context,
      `${DASHBOARD}?range=90d&bucket=hour`,
    );
    const body = await settled(page, exchange, 1);
    // The URL asked for 2,160 hourly points; the request did not.
    expect(lastRequest(exchange).bucket).toBe('day');
    expect(spanOf(lastRequest(exchange))).toBe(90 * DAY);
    expect(body.series.redirects).toHaveLength(91);

    const bucket = page.getByRole('combobox', { name: 'Bucket', exact: true });
    await expect(bucket).toHaveValue('day');
    await expect(bucket.locator('option')).toHaveText([
      'Hour (range too long)',
      'Day',
      'Week',
    ]);
    await expect(bucket.locator('option').nth(0)).toBeDisabled();
    await expect(bucket.locator('option').nth(1)).toBeEnabled();
    await expect(bucket.locator('option').nth(2)).toBeEnabled();
    await expect(page.getByText(/at most 744 points/)).toBeVisible();

    // 30 days still allow it: 721 points.
    await page.getByRole('combobox', { name: 'Time range' }).selectOption('30d');
    await settled(page, exchange, 2);
    await expect(bucket.locator('option').nth(0)).toBeEnabled();
    await bucket.selectOption('hour');
    const hourly = await settled(page, exchange, 3);
    expect(lastRequest(exchange).bucket).toBe('hour');
    expect(hourly.series.redirects).toHaveLength(30 * 24 + 1);
    await expect(page.getByRole('alert')).toHaveCount(0);
  });

  for (const [name, search] of [
    ['a reversed custom range', '?range=custom&from=2026-03-07&to=2026-03-01'],
    ['a custom range that is not a date', '?range=custom&from=soon&to=later'],
    ['an unknown preset and timezone', '?range=5y&tz=mars'],
    ['bucket=minute', '?bucket=minute'],
  ] as const) {
    test(`hand-edited parameters fall back without an error: ${name}`, async ({
      page,
      context,
    }) => {
      const exchange = await open(page, context, `${DASHBOARD}${search}`);
      const body = await settled(page, exchange, 1);
      // The defaults: the last 24 hours by hour.
      expect(Object.keys(lastRequest(exchange)).sort()).toEqual(
        SENT_PARAMETERS,
      );
      expect(lastRequest(exchange).bucket).toBe('hour');
      expect(spanOf(lastRequest(exchange))).toBe(DAY);
      expect(body.range.bucket).toBe('hour');

      await expect(page.getByRole('combobox', { name: 'Time range' })).toHaveValue(
        '24h',
      );
      await expect(
        page.getByRole('combobox', { name: 'Bucket', exact: true }),
      ).toHaveValue('hour');
      await expect(
        page.getByRole('combobox', { name: 'Bucket', exact: true }).locator('option'),
      ).toHaveText(['Hour', 'Day', 'Week']);
      await expect(page.getByRole('alert')).toHaveCount(0);
      await expectMetric(page, 'Total redirects', sent.redirects);
      expect(exchange.requests).toHaveLength(1);
    });
  }
});

test.describe('analytics overview page', () => {
  const SEARCH = '?range=7d&bucket=week&tz=utc';

  async function expectPage(
    page: Page,
    exchange: Exchange,
    answer: number,
  ): Promise<void> {
    const body = await settled(page, exchange, answer);
    await expect(
      page.getByRole('heading', { level: 1, name: 'Analytics Overview' }),
    ).toBeVisible();
    expect(searchOf(page)).toEqual({ range: '7d', bucket: 'week', tz: 'utc' });
    expect(lastRequest(exchange)).toMatchObject({
      bucket: 'week',
      timezone: 'UTC',
    });
    expect(spanOf(lastRequest(exchange))).toBe(7 * DAY);
    expect(body.range.bucket).toBe('week');

    await expect(page.getByRole('combobox', { name: 'Time range' })).toHaveValue(
      '7d',
    );
    await expect(
      page.getByRole('combobox', { name: 'Bucket', exact: true }),
    ).toHaveValue('week');
    await expect(page.getByTestId('overview-range')).toContainText(
      /UTC – .* UTC, weekly buckets/,
    );

    const traffic = page.getByRole('region', { name: 'Traffic volume' });
    await expectMetric(page, 'Total redirects', body.totals.redirects);
    await expectMetric(page, 'Successful redirects', sent.successful);
    await expectMetric(page, 'Failed redirects', sent.failed);
    await expectMetric(page, 'Active URL pairs', sent.activeLinks);
    expect(body.totals.redirects).toBe(sent.redirects);
    const canvas = traffic
      .getByRole('figure', { name: 'Redirects over time' })
      .locator('canvas');
    await expect.poll(() => paintedPixels(canvas)).toBeGreaterThan(200);

    // Identity and security numbers are not collected yet.
    const identities = page.getByRole('region', { name: 'Unique identities' });
    await expect(identities.getByText('Not collected yet')).toHaveCount(3);
    await expectNotCollected(page, [
      'Unique visitor profiles',
      'Unique fingerprints',
      'Unique IPs',
      'Suspicious events',
      'Bot-like events',
      'Tampering events',
      'Fingerprint regeneration attempts',
    ]);
    const lists = page.getByRole('region', {
      name: 'Top links and referrers',
    });
    await expect(lists.getByText('Not available yet')).toHaveCount(2);
    await expect(page.getByRole('alert')).toHaveCount(0);
  }

  test('works by deep link with search parameters, and after a reload', async ({
    page,
    context,
  }) => {
    const exchange = await open(page, context, `${OVERVIEW_PAGE}${SEARCH}`);
    await expectPage(page, exchange, 1);

    await page.reload();
    await expectPage(page, exchange, 2);
    // The reload asked for the same selection (resolved against a new now).
    expect(exchange.requests[1]).toMatchObject({
      bucket: exchange.requests[0]?.bucket,
      timezone: exchange.requests[0]?.timezone,
    });
  });

  test('shares the range with the dashboard across navigation', async ({
    page,
    context,
  }) => {
    const exchange = await open(page, context, `${DASHBOARD}${SEARCH}`);
    await settled(page, exchange, 1);
    await page
      .getByRole('navigation', { name: 'Main navigation' })
      .getByRole('link', { name: 'Analytics Overview' })
      .click();
    await expect(
      page.getByRole('heading', { level: 1, name: 'Analytics Overview' }),
    ).toBeVisible();
    expect(new URL(page.url()).pathname).toBe(OVERVIEW_PAGE);
    await expectSearch(page, { range: '7d', bucket: 'week', tz: 'utc' });
    await expectMetric(page, 'Total redirects', sent.redirects);
    // Same selection, same cached result: nothing new was requested.
    expect(exchange.requests).toHaveLength(1);
  });
});

test.describe('release build: a malformed overview body', () => {
  for (const [name, patch] of [
    ['a total that is not a number', { totals: { redirects: 'many' } }],
    ['a series that is not an array', { series: { redirects: {}, suspicious: [] } }],
    ['a point without a count', { series: { redirects: [{ bucket_start: 0 }], suspicious: [] } }],
    ['a tracking flag that is not a boolean', { tracking: { available: 'no' } }],
  ] as const) {
    test(`${name} becomes the invalid-response error state`, async ({
      page,
      context,
    }) => {
      await page.route(isOverviewUrl, async (route) => {
        const response = await route.fetch();
        const body = (await response.json()) as Record<string, object>;
        const malformed: Record<string, object> = { ...body };
        for (const [key, value] of Object.entries(patch)) {
          malformed[key] =
            key === 'totals' ? { ...body[key], ...value } : value;
        }
        await route.fulfill({ response, json: malformed });
      });
      const exchange = await open(page, context, DASHBOARD);

      const alert = page.getByRole('alert');
      await expect(alert).toContainText('Unexpected response');
      await expect(alert).toContainText(
        'The server sent a response this console cannot read.',
      );
      // Nothing of the body is rendered; the page did not crash or retry.
      await expect(page.getByTestId('metric-value')).toHaveCount(0);
      await expect(page.getByTestId('overview-range')).toHaveCount(0);
      await expect(page.locator('canvas')).toHaveCount(0);
      await expect(alert.getByRole('button', { name: 'Try again' })).toHaveCount(
        0,
      );
      await expect(
        page.getByRole('heading', { level: 1, name: 'Dashboard' }),
      ).toBeVisible();
      expect(exchange.requests).toHaveLength(1);
    });
  }
});

test.describe('Content-Security-Policy', () => {
  test('charts, bucket changes, a narrow viewport and both pages raise no violation; the policy is enforced', async ({
    page,
    context,
    problems,
  }) => {
    await context.addCookies(sessionCookies);
    const exchange = watchOverview(page);
    const first = await page.goto(analyticsUrl(`${DASHBOARD}?range=7d`));
    // The REAL listener's policy, as served with the page.
    const csp = first?.headers()['content-security-policy'] ?? '';
    for (const directive of [
      "default-src 'self'",
      "script-src 'self'",
      "style-src 'self'",
      "connect-src 'self'",
      "object-src 'none'",
      "frame-ancestors 'none'",
    ]) {
      expect(csp).toContain(directive);
    }
    expect(csp).not.toContain('unsafe-inline');
    expect(csp).not.toContain('unsafe-eval');
    await settled(page, exchange, 1);

    // Hover the chart: the read-out (a React element, no HTML tooltip)
    // fills in.
    const figure = redirectsFigure(page);
    const canvas = figure.locator('canvas');
    await expect.poll(() => paintedPixels(canvas)).toBeGreaterThan(200);
    const readout = figure.getByTestId('chart-readout');
    await expect(readout).toHaveText('Point at the chart to read a value.');
    await hoverAcross(canvas);
    await expect(readout).not.toHaveText('Point at the chart to read a value.');
    await expect(readout).toContainText(/\d/);

    // Change the bucket twice (the chart is updated in place).
    const bucket = page.getByRole('combobox', { name: 'Bucket', exact: true });
    await bucket.selectOption('hour');
    await settled(page, exchange, 2);
    await bucket.selectOption('week');
    await settled(page, exchange, 3);
    await expect.poll(() => paintedPixels(canvas)).toBeGreaterThan(200);

    // A narrow viewport: the chart follows (its resize path) and stays
    // painted.
    await page.setViewportSize({ width: 420, height: 900 });
    await expect
      .poll(async () => (await canvas.boundingBox())?.width ?? 9999)
      .toBeLessThanOrEqual(420);
    await expect.poll(() => paintedPixels(canvas)).toBeGreaterThan(200);
    await redirectsTableToggle(page).click();
    await expect(figure.getByRole('table')).toBeVisible();

    // The other page, loaded as a document of its own.
    await page.setViewportSize({ width: 1280, height: 900 });
    const second = await page.goto(
      analyticsUrl(`${OVERVIEW_PAGE}?range=30d&bucket=day`),
    );
    expect(second?.headers()['content-security-policy']).toBe(csp);
    await settled(page, exchange, 4);
    const overviewCanvas = redirectsFigure(page).locator('canvas');
    await expect.poll(() => paintedPixels(overviewCanvas)).toBeGreaterThan(200);
    await hoverAcross(overviewCanvas);
    await expect(
      redirectsFigure(page).getByTestId('chart-readout'),
    ).toContainText(/\d/);
    // And back, client-side.
    await page
      .getByRole('navigation', { name: 'Main navigation' })
      .getByRole('link', { name: 'Dashboard' })
      .click();
    await expect(
      page.getByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeVisible();
    await expect
      .poll(() => paintedPixels(redirectsFigure(page).locator('canvas')))
      .toBeGreaterThan(200);

    // Nothing the application did violated the policy.
    expect(problems.cspViolations).toEqual([]);
    expect(problems.consoleErrors).toEqual([]);
    expect(problems.pageErrors).toEqual([]);
    expect(problems.failedResponses).toEqual([]);

    // Positive control: the policy IS enforced on this page - an inline
    // style, which a chart library would typically inject, is refused and
    // reported. (Evaluated through the DevTools protocol, which the policy
    // does not govern; the attribute it sets is.)
    problems.inspectedByTest = true;
    const applied = await page.evaluate(() => {
      const probe = document.createElement('div');
      probe.setAttribute('style', 'color: rgb(1, 2, 3)');
      document.body.appendChild(probe);
      return getComputedStyle(probe).color;
    });
    expect(applied).not.toBe('rgb(1, 2, 3)');
    await expect
      .poll(() => problems.cspViolations)
      .toContainEqual(expect.stringMatching(/^style-src(-attr)? <- inline$/));
    expect(problems.pageErrors).toEqual([]);
  });
});

test.describe('dashboard: a spent request budget', () => {
  test('a 429 keeps the earlier data and says when to try again (Retry-After)', async ({
    page,
    problems,
  }) => {
    test.setTimeout(90_000);
    // The page provokes a 429 on purpose; it is asserted below.
    problems.inspectedByTest = true;
    // A session of its own: its budget is spent on purpose.
    const exchange = watchOverview(page);
    await signInToAnalytics(page);
    await settled(page, exchange, 1);
    await expectMetric(page, 'Total redirects', sent.redirects);

    // Spend the rest of the session's budget (120 requests per minute by
    // default) outside the page, with the same cookie.
    let retryAfter = '';
    for (let attempt = 0; attempt < 200 && retryAfter === ''; attempt += 1) {
      const response = await page.request.get(analyticsUrl(OVERVIEW));
      if (response.status() === 429) {
        retryAfter = response.headers()['retry-after'] ?? '';
      } else {
        expect(response.status()).toBe(200);
      }
    }
    expect(retryAfter).toMatch(/^\d+$/);

    // The next selection is refused: the earlier result stays, labelled.
    const refused = page.waitForResponse(
      (response) =>
        new URL(response.url()).pathname === OVERVIEW &&
        response.status() === 429,
    );
    await page
      .getByRole('combobox', { name: 'Bucket', exact: true })
      .selectOption('day');
    const seconds = Number((await refused).headers()['retry-after']);
    expect(seconds).toBeGreaterThan(0);
    expect(seconds).toBeLessThanOrEqual(60);

    const alert = page.getByRole('alert');
    await expect(alert).toContainText('Too many requests: showing earlier data');
    await expect(alert).toContainText(
      `This session sent too many requests. Try again in ${String(seconds)} s.`,
    );
    await expect(alert).toContainText(/Request ID: [0-9a-f]{32}/);
    await expect(alert.getByRole('button', { name: 'Try again' })).toBeVisible();
    await expect(page.getByTestId('overview-range')).toContainText(
      'Earlier data',
    );
    await expect(page.getByTestId('overview-range')).toContainText(
      'hourly buckets',
    );
    await expectMetric(page, 'Total redirects', sent.redirects);
    await expect(
      page.getByRole('combobox', { name: 'Bucket', exact: true }),
    ).toHaveValue('day');
    // One refused request, not retried automatically.
    expect(exchange.requests).toHaveLength(2);

    expect(problems.cspViolations).toEqual([]);
    expect(problems.pageErrors).toEqual([]);
    expect(problems.failedResponses).toEqual([`429 GET ${OVERVIEW}`]);
  });
});
