import { createMemoryHistory, RouterProvider } from '@tanstack/react-router';
import { render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import { AppProviders, createQueryClient } from '../app/providers';
import { createAppRouter } from '../app/router';
import { browserTimeZone, MAX_EPOCH_SECONDS } from '../model/analytics';
import { fillSeries } from '../model/analyticsOverview';
import { fakeCharts } from '../test/fakeECharts';
import {
  analyticsOverviewResponse,
  makeOverview,
  mockAnalytics,
} from '../test/msw/analyticsOverview';
import { apiPath } from '../test/msw/handlers';
import {
  ADMIN_IDENTITY,
  apiErrorResponse,
  mockBackend,
  READ_ONLY_IDENTITY,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp } from '../test/renderApp';

const OVERVIEW = '/admin/api/v1/analytics/overview';

// Whole-application tests; generous under a loaded, parallel run.
vi.setConfig({ testTimeout: 20_000 });

// 2026-03-01 .. 2026-03-07 as whole UTC days: seven daily buckets.
const FROM = Date.UTC(2026, 2, 1) / 1000;
const TO = Date.UTC(2026, 2, 8) / 1000 - 1;
const WEEK_URL = '?range=custom&from=2026-03-01&to=2026-03-07&tz=utc';
const WEEK_RANGE = { from: FROM, to: TO, bucket: 'day' } as const;
const WEEK = makeOverview(WEEK_RANGE);

const DASHBOARD_METRICS = [
  'Total redirects',
  'Successful redirects',
  'Failed redirects',
  'Unique visitor profiles',
  'Unique fingerprints',
  'Unique IPs',
  'Active URL pairs',
  'Suspicious events',
  'Bot-like events',
  'Fingerprint regeneration attempts',
];

const TRACKING_METRICS = [
  'Unique visitor profiles',
  'Unique fingerprints',
  'Unique IPs',
  'Suspicious events',
  'Bot-like events',
  'Fingerprint regeneration attempts',
];

/** Query parameters of every overview request so far, oldest first. */
function overviewRequests(): Record<string, string>[] {
  return mockBackend
    .requestsTo('GET', OVERVIEW)
    .map((entry) =>
      Object.fromEntries(new URLSearchParams(entry.path.split('?')[1] ?? '')),
    );
}

function lastRequest(): Record<string, string> {
  const all = overviewRequests();
  return all[all.length - 1] ?? {};
}

function metric(name: string): HTMLElement {
  return screen.getByRole('group', { name });
}

function metricValue(name: string): string | null {
  return within(metric(name)).getByTestId('metric-value').getAttribute('title');
}

/** Resolves once a result is on screen. */
async function loaded(): Promise<HTMLElement> {
  return screen.findByTestId('overview-range');
}

function tableCells(table: HTMLElement): (string | null)[][] {
  return within(table)
    .getAllByRole('row')
    .map((row) =>
      Array.from(row.querySelectorAll('th,td'), (cell) => cell.textContent),
    );
}

describe('/admin/dashboard', () => {
  it('shows a skeleton, then the widgets bound to analytics.overview', async () => {
    let release: () => void = () => undefined;
    const gate = new Promise<void>((resolve) => {
      release = resolve;
    });
    server.use(
      http.get(apiPath('/analytics/overview'), async ({ request }) => {
        mockBackend.record(request);
        await gate;
        return analyticsOverviewResponse(request);
      }),
    );
    renderApp(`/admin/dashboard${WEEK_URL}`);

    expect(
      await screen.findByRole('status', { name: 'Loading analytics' }),
    ).toBeInTheDocument();
    expect(screen.getAllByTestId('metric-skeleton')).toHaveLength(10);
    expect(screen.queryByTestId('overview-range')).not.toBeInTheDocument();

    release();
    const caption = await loaded();
    expect(
      screen.queryByRole('status', { name: 'Loading analytics' }),
    ).not.toBeInTheDocument();
    expect(
      screen.getByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();

    // One request, with exactly the wire parameters of the selection.
    expect(overviewRequests()).toEqual([
      {
        from: String(FROM),
        to: String(TO),
        bucket: 'day',
        timezone: 'UTC',
      },
    ]);

    // The caption names the range the server applied, in the display zone.
    expect(caption).toHaveTextContent(
      'Data for Mar 01, 2026, 00:00 UTC – Mar 07, 2026, 23:59 UTC, daily buckets',
    );

    const grid = screen.getByRole('group', { name: 'Key metrics' });
    expect(
      within(grid)
        .getAllByRole('group')
        .map((card) => card.getAttribute('aria-label')),
    ).toEqual(DASHBOARD_METRICS);
    expect(metricValue('Total redirects')).toBe('139');
    expect(metricValue('Successful redirects')).toBe('126');
    expect(metric('Successful redirects')).toHaveTextContent(
      '90.6% of redirects',
    );
    expect(metricValue('Failed redirects')).toBe('13');
    expect(metric('Failed redirects')).toHaveTextContent('9.4% of redirects');
    expect(metricValue('Active URL pairs')).toBe('113');
  });

  it('shows tracking numbers the server does not collect yet as "Not collected yet", not 0', async () => {
    // The mock's default, like the server's: `tracking: {available: false}`.
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    for (const name of TRACKING_METRICS) {
      const card = metric(name);
      expect(card).toHaveAttribute('data-state', 'not-collected');
      expect(within(card).getByText('Not collected yet')).toBeInTheDocument();
      expect(
        within(card).queryByTestId('metric-value'),
      ).not.toBeInTheDocument();
    }
    // The suspicious chart says the same instead of drawing a flat line.
    expect(
      screen.queryByRole('figure', { name: 'Suspicious events over time' }),
    ).not.toBeInTheDocument();
    expect(
      screen.getByText(/This is not a measured zero\./),
    ).toBeInTheDocument();
  });

  it('infers "Not collected yet" from a body without the tracking flag', async () => {
    // Robustness only: the server always sends the flag. Without it, zeros
    // next to redirects are read as "not collected".
    mockAnalytics.setTracking(undefined);
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    expect(metricValue('Total redirects')).toBe('139');
    for (const name of TRACKING_METRICS) {
      expect(metric(name)).toHaveAttribute('data-state', 'not-collected');
    }
  });

  it('without the flag, shows tracking numbers, zeros included, once tracking reports anything', async () => {
    mockAnalytics.setTracking(undefined);
    mockAnalytics.respondWith((range) =>
      makeOverview(range, {
        totals: {
          unique_visitor_profiles: 1234,
          unique_fingerprints: 1300,
          unique_ips: 987,
          suspicious_events: 5,
        },
        suspicious: [{ bucket_start: FROM + 86_400, count: 5 }],
      }),
    );
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    expect(metricValue('Unique visitor profiles')).toBe('1,234');
    expect(metricValue('Unique fingerprints')).toBe('1,300');
    expect(metricValue('Unique IPs')).toBe('987');
    expect(metricValue('Suspicious events')).toBe('5');
    // Measured zeros.
    expect(metricValue('Bot-like events')).toBe('0');
    expect(metricValue('Fingerprint regeneration attempts')).toBe('0');
    expect(screen.queryByText('Not collected yet')).not.toBeInTheDocument();

    const figure = screen.getByRole('figure', {
      name: 'Suspicious events over time',
    });
    const rows = tableCells(within(figure).getByRole('table'));
    expect(rows).toHaveLength(8);
    expect(rows[2]).toEqual(['Mar 02, 2026', '5']);
  });

  it('still completes a sparse redirect series (no misalignment with a filled one)', async () => {
    mockAnalytics.respondWith((range) =>
      makeOverview(range, {
        redirects: WEEK.series.redirects.filter((point) => point.count > 0),
      }),
    );
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    const figure = screen.getByRole('figure', { name: 'Redirects over time' });
    expect(
      tableCells(within(figure).getByRole('table')).map((row) => row[1]),
    ).toEqual(['Redirects', '10', '17', '24', '31', '0', '45', '12']);
  });

  it('draws the redirect series, zero-filled, with a matching data table', async () => {
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    const figure = screen.getByRole('figure', { name: 'Redirects over time' });
    const expected = fillSeries(WEEK.series.redirects, WEEK_RANGE);
    // The fixture is zero-filled like the server's series; the client's
    // own filling changes nothing.
    expect(WEEK.series.redirects).toHaveLength(7);
    expect(expected).toEqual(WEEK.series.redirects);
    expect(expected.map((point) => point.count)).toEqual([
      10, 17, 24, 31, 0, 45, 12,
    ]);

    expect(tableCells(within(figure).getByRole('table'))).toEqual([
      ['Bucket (UTC)', 'Redirects'],
      ['Mar 01, 2026', '10'],
      ['Mar 02, 2026', '17'],
      ['Mar 03, 2026', '24'],
      ['Mar 04, 2026', '31'],
      ['Mar 05, 2026', '0'],
      ['Mar 06, 2026', '45'],
      ['Mar 07, 2026', '12'],
    ]);
    await waitFor(() => {
      expect(fakeCharts.optionIn(figure)).toMatchObject({
        series: [{ data: [10, 17, 24, 31, 0, 45, 12] }],
      });
    });
    expect(figure).toHaveAccessibleDescription(
      /Redirects: 139 in total, peak 45 at Mar 06, 2026\./,
    );
  });

  it('follows tracking.available = false even where the inference would show zeros', async () => {
    // An empty range: without the field these cards would read "0".
    mockAnalytics.empty();
    mockAnalytics.setTracking(false);
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    for (const name of TRACKING_METRICS) {
      expect(metric(name)).toHaveAttribute('data-state', 'not-collected');
    }
    expect(metricValue('Total redirects')).toBe('0');
    expect(metricValue('Active URL pairs')).toBe('0');
    expect(
      screen.queryByRole('figure', { name: 'Suspicious events over time' }),
    ).not.toBeInTheDocument();
    expect(screen.getByText(/This is not a measured zero\./)).toBeInTheDocument();
    expect(screen.getByText('No redirects in this range')).toBeInTheDocument();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });

  it('follows tracking.available = false over non-zero tracking numbers', async () => {
    mockAnalytics.respondWith((range) =>
      makeOverview(range, {
        totals: { unique_ips: 40, suspicious_events: 7 },
        suspicious: [{ bucket_start: FROM, count: 7 }],
      }),
    );
    mockAnalytics.setTracking(false);
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    for (const name of TRACKING_METRICS) {
      expect(metric(name)).toHaveAttribute('data-state', 'not-collected');
    }
    expect(
      screen.queryByRole('figure', { name: 'Suspicious events over time' }),
    ).not.toBeInTheDocument();
  });

  it('follows tracking.available = true: zeros next to redirects are real zeros', async () => {
    // With `false` (the default), or without the field, this fixture reads
    // "Not collected yet".
    mockAnalytics.setTracking(true);
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    for (const name of TRACKING_METRICS) {
      expect(metric(name)).toHaveAttribute('data-state', 'value');
      expect(metricValue(name)).toBe('0');
    }
    expect(screen.queryByText('Not collected yet')).not.toBeInTheDocument();
    expect(
      screen.getByText('No suspicious events in this range'),
    ).toBeInTheDocument();
  });

  it.each([
    ['a total that is not a number', { totals: { redirects: 'many' } }],
    ['a missing series', { series: { redirects: [] } }],
    ['a point without a count', { series: { redirects: [{ bucket_start: 0 }], suspicious: [] } }],
    ['a tracking flag that is not a boolean', { tracking: { available: 'no' } }],
    ['an unknown bucket', { range: { from: FROM, to: TO, bucket: 'minute' } }],
  ])('shows the invalid_response error state for %s', async (_name, patch) => {
    server.use(
      http.get(apiPath('/analytics/overview'), ({ request }) => {
        mockBackend.record(request);
        const body = makeOverview(WEEK_RANGE) as unknown as Record<
          string,
          Record<string, unknown>
        >;
        for (const [key, value] of Object.entries(patch)) {
          body[key] =
            key === 'totals' ? { ...body[key], ...value } : { ...value };
        }
        return HttpResponse.json(body);
      }),
    );
    renderApp(`/admin/dashboard${WEEK_URL}`);
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Unexpected response');
    expect(alert).toHaveTextContent(
      'The server sent a response this console cannot read.',
    );
    // Nothing of the malformed body is rendered, and nothing is retried.
    expect(screen.queryByTestId('metric-value')).not.toBeInTheDocument();
    expect(screen.queryByTestId('overview-range')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: 'Try again' }),
    ).not.toBeInTheDocument();
    expect(overviewRequests()).toHaveLength(1);
  });

  it('shows "Not collected yet" on the tracking cards of a fresh deployment', async () => {
    // Zero redirects and `tracking: {available: false}`, exactly what a
    // new installation answers. Inferring from the numbers showed these
    // cards as measured zeros; the flag says they are not measured at all.
    mockAnalytics.empty();
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    for (const name of TRACKING_METRICS) {
      const card = metric(name);
      expect(card).toHaveAttribute('data-state', 'not-collected');
      expect(within(card).getByText('Not collected yet')).toBeInTheDocument();
      expect(
        within(card).queryByTestId('metric-value'),
      ).not.toBeInTheDocument();
    }
    // What the server does measure is a real zero.
    for (const name of DASHBOARD_METRICS.filter(
      (entry) => !TRACKING_METRICS.includes(entry),
    )) {
      expect(metricValue(name)).toBe('0');
    }
    expect(screen.getByText('No redirects in this range')).toBeInTheDocument();
    expect(
      screen.queryByText('No suspicious events in this range'),
    ).not.toBeInTheDocument();
    expect(screen.getByText(/This is not a measured zero\./)).toBeInTheDocument();
    // The top lists degrade to their unavailable state.
    expect(screen.getAllByText('Not available yet')).toHaveLength(2);
    expect(fakeCharts.all).toHaveLength(0);
  });

  it('without the flag, an empty database reads as ordinary zeros', async () => {
    // The fallback for a body that predates `tracking`: nothing happened,
    // so there is nothing to infer "not collected" from.
    mockAnalytics.empty();
    mockAnalytics.setTracking(undefined);
    renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    for (const name of DASHBOARD_METRICS) {
      expect(metricValue(name)).toBe('0');
    }
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(screen.queryByText('Not collected yet')).not.toBeInTheDocument();
    expect(screen.getByText('No redirects in this range')).toBeInTheDocument();
    expect(
      screen.getByText('No suspicious events in this range'),
    ).toBeInTheDocument();
    // The top lists degrade to their unavailable state.
    expect(screen.getAllByText('Not available yet')).toHaveLength(2);
    expect(fakeCharts.all).toHaveLength(0);
  });

  it('never requests a range beyond the server cap, whatever the URL says', async () => {
    // from / to above 4,000,000,000 s are `400 invalid_request` (and the
    // mock refuses them like the server): a far-future custom range in the
    // URL is repaired to the default range instead of being sent.
    renderApp('/admin/dashboard?range=custom&from=9999-01-01&to=9999-12-31&tz=utc');
    await loaded();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(overviewRequests()).toHaveLength(1);
    const request = lastRequest();
    expect(Number(request.to)).toBeLessThanOrEqual(MAX_EPOCH_SECONDS);
    expect(Number(request.to) - Number(request.from)).toBe(86_400);
    expect(request.bucket).toBe('hour');
    expect(screen.getByRole('combobox', { name: 'Time range' })).toHaveValue(
      '24h',
    );
  });

  it('presents a 429 exactly as a list page does', async () => {
    // One per-session budget covers every admin read route, and both kinds
    // of page describe the refusal through the same component.
    const text = async (): Promise<string> =>
      (await screen.findByRole('alert')).textContent.replace(
        /req_test_\d+/,
        'req_test_N',
      );
    mockBackend.rateLimitReads();
    const dashboard = renderApp(`/admin/dashboard${WEEK_URL}`);
    const onDashboard = await text();
    dashboard.unmount();

    renderApp('/admin/url-pairs');
    const onList = await text();
    expect(onList).toBe(onDashboard);
    expect(onList).toContain('Too many requests');
    expect(onList).toContain(
      'This session sent too many requests. Try again in 42 s.',
    );
    expect(screen.getByRole('button', { name: 'Try again' })).toBeInTheDocument();
  });

  it('issues one request per change of range, bucket or timezone', async () => {
    const user = userEvent.setup();
    renderApp('/admin/dashboard');
    const caption = await loaded();
    expect(overviewRequests()).toHaveLength(1);
    const first = lastRequest();
    expect(Object.keys(first).sort()).toEqual([
      'bucket',
      'from',
      'timezone',
      'to',
    ]);
    expect(first.bucket).toBe('hour');
    expect(first.timezone).toBe(browserTimeZone());
    expect(Number(first.to) - Number(first.from)).toBe(86_400);
    expect(Math.abs(Number(first.to) - Date.now() / 1000)).toBeLessThan(120);

    // Range (top bar).
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Time range' }),
      '7d',
    );
    await waitFor(() => {
      expect(caption).toHaveTextContent('daily buckets');
    });
    expect(overviewRequests()).toHaveLength(2);
    expect(lastRequest().bucket).toBe('day');
    expect(Number(lastRequest().to) - Number(lastRequest().from)).toBe(
      7 * 86_400,
    );

    // Bucket (page).
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Bucket' }),
      'week',
    );
    await waitFor(() => {
      expect(caption).toHaveTextContent('weekly buckets');
    });
    expect(overviewRequests()).toHaveLength(3);
    expect(lastRequest().bucket).toBe('week');

    // Timezone (top bar): the API still gets UTC epoch seconds.
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Timezone' }),
      'utc',
    );
    await waitFor(() => {
      expect(overviewRequests()).toHaveLength(4);
    });
    expect(lastRequest()).toMatchObject({ bucket: 'week', timezone: 'UTC' });
    await waitFor(() => {
      expect(caption).toHaveTextContent(/UTC – .* UTC, weekly buckets/);
    });
    expect(overviewRequests()).toHaveLength(4);
  });

  it('does not let a long range ask for hourly buckets', async () => {
    renderApp('/admin/dashboard?range=90d&bucket=hour');
    await loaded();
    // The URL asked for 2,160 points; the request did not.
    expect(overviewRequests()).toHaveLength(1);
    expect(lastRequest().bucket).toBe('day');

    const bucket = screen.getByRole('combobox', { name: 'Bucket' });
    expect(bucket).toHaveValue('day');
    const options = within(bucket).getAllByRole('option');
    expect(
      options.map((option) => [
        option.textContent,
        (option as HTMLOptionElement).disabled,
      ]),
    ).toEqual([
      ['Hour (range too long)', true],
      ['Day', false],
      ['Week', false],
    ]);
    expect(bucket).toHaveAccessibleDescription(/at most 744 points/);
  });

  it('offers no minute bucket and every bucket on a short range', async () => {
    renderApp('/admin/dashboard?range=30d');
    await loaded();
    const options = within(
      screen.getByRole('combobox', { name: 'Bucket' }),
    ).getAllByRole('option') as HTMLOptionElement[];
    expect(options.map((option) => option.value)).toEqual([
      'hour',
      'day',
      'week',
    ]);
    expect(options.every((option) => !option.disabled)).toBe(true);
  });

  it('reports a failure with its request id and loads on "Try again"', async () => {
    const user = userEvent.setup();
    let failing = true;
    server.use(
      http.get(apiPath('/analytics/overview'), ({ request }) => {
        mockBackend.record(request);
        return failing
          ? apiErrorResponse(500, 'internal_error', 'boom')
          : analyticsOverviewResponse(request);
      }),
    );
    renderApp(`/admin/dashboard${WEEK_URL}`);

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Something went wrong');
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    // No number is shown for a failed load.
    expect(screen.queryByTestId('metric-value')).not.toBeInTheDocument();
    expect(screen.queryByTestId('overview-range')).not.toBeInTheDocument();

    failing = false;
    await user.click(screen.getByRole('button', { name: 'Try again' }));
    await loaded();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(metricValue('Total redirects')).toBe('139');
  });

  it('does not offer a retry for a request the server calls invalid', async () => {
    server.use(
      http.get(apiPath('/analytics/overview'), ({ request }) => {
        mockBackend.record(request);
        return apiErrorResponse(400, 'invalid_request', 'bucket is invalid');
      }),
    );
    renderApp(`/admin/dashboard${WEEK_URL}`);
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Invalid request');
    expect(alert).toHaveTextContent('bucket is invalid');
    expect(
      screen.queryByRole('button', { name: 'Try again' }),
    ).not.toBeInTheDocument();
    expect(overviewRequests()).toHaveLength(1);
  });

  it('reports a 429 on the first load without retrying on its own', async () => {
    const user = userEvent.setup();
    mockBackend.rateLimitReads();
    renderApp(`/admin/dashboard${WEEK_URL}`);

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Too many requests');
    // The wait comes from the server's Retry-After header.
    expect(alert).toHaveTextContent(
      'This session sent too many requests. Try again in 42 s.',
    );
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    expect(screen.queryByTestId('metric-value')).not.toBeInTheDocument();
    expect(overviewRequests()).toHaveLength(1);

    mockBackend.rateLimitReads(0);
    await user.click(screen.getByRole('button', { name: 'Try again' }));
    await loaded();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(overviewRequests()).toHaveLength(2);
    expect(overviewRequests()[1]).toEqual(overviewRequests()[0]);
  });

  it('keeps the last good data on a 429, marked as earlier data with the range it covers', async () => {
    const user = userEvent.setup();
    renderApp(`/admin/dashboard${WEEK_URL}`);
    const caption = await loaded();
    expect(caption).toHaveTextContent('daily buckets');
    expect(screen.queryByText('Earlier data')).not.toBeInTheDocument();

    mockBackend.rateLimitReads();
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Bucket' }),
      'week',
    );

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Too many requests: showing earlier data');
    expect(alert).toHaveTextContent('Try again in 42 s.');
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    // Unambiguous: the range the numbers cover vs. the one that was asked.
    expect(alert).toHaveTextContent(
      'The numbers below cover Mar 01, 2026, 00:00 UTC – Mar 07, 2026, 23:59 UTC, daily buckets, ' +
        'not necessarily the selected range (2026-03-01 to 2026-03-07, by week).',
    );
    const staleCaption = screen.getByTestId('overview-range');
    expect(staleCaption).toHaveTextContent('Earlier data');
    expect(staleCaption).toHaveTextContent(
      'Data for Mar 01, 2026, 00:00 UTC – Mar 07, 2026, 23:59 UTC, daily buckets',
    );
    // The numbers are still there, dimmed, and so is the chart.
    expect(metricValue('Total redirects')).toBe('139');
    expect(
      within(metric('Total redirects')).getByTestId('metric-value'),
    ).toHaveClass('opacity-60');
    const figure = screen.getByRole('figure', { name: 'Redirects over time' });
    expect(figure.querySelector('[data-stale="true"]')).not.toBeNull();
    expect(within(figure).getAllByRole('row')).toHaveLength(8);
    // The selector shows what was asked for; one request, not retried.
    expect(screen.getByRole('combobox', { name: 'Bucket' })).toHaveValue(
      'week',
    );
    expect(overviewRequests()).toHaveLength(2);
    expect(lastRequest().bucket).toBe('week');

    mockBackend.rateLimitReads(0);
    await user.click(screen.getByRole('button', { name: 'Try again' }));
    await waitFor(() => {
      expect(screen.getByTestId('overview-range')).toHaveTextContent(
        'weekly buckets',
      );
    });
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(screen.queryByText('Earlier data')).not.toBeInTheDocument();
    expect(
      within(metric('Total redirects')).getByTestId('metric-value'),
    ).not.toHaveClass('opacity-60');
    expect(overviewRequests()).toHaveLength(3);
  });

  it('is the same page for a read-only user', async () => {
    renderApp(`/admin/dashboard${WEEK_URL}`, { as: 'read-only' });
    await loaded();
    expect(screen.getByTestId('role-badge')).toHaveTextContent('Read-only');
    expect(metricValue('Total redirects')).toBe('139');
    expect(
      screen.getByRole('figure', { name: 'Redirects over time' }),
    ).toBeInTheDocument();
    expect(overviewRequests()).toHaveLength(1);
  });

  it('requests nothing for a user without analytics:read', async () => {
    renderApp('/admin/dashboard', {
      as: {
        ...READ_ONLY_IDENTITY,
        permissions: READ_ONLY_IDENTITY.permissions.filter(
          (permission) => permission !== 'analytics:read',
        ),
      },
    });
    expect(await screen.findByText('Not available')).toBeInTheDocument();
    expect(
      screen.getByText('Your role does not include analytics.'),
    ).toBeInTheDocument();
    expect(screen.queryByRole('combobox', { name: 'Bucket' })).toBeNull();
    expect(overviewRequests()).toHaveLength(0);
  });

  it('purges the analytics cache on logout', async () => {
    const user = userEvent.setup();
    mockBackend.signIn(ADMIN_IDENTITY);
    const queryClient = createQueryClient();
    const router = createAppRouter(
      createMemoryHistory({ initialEntries: [`/admin/dashboard${WEEK_URL}`] }),
    );
    render(
      <AppProviders queryClient={queryClient}>
        <RouterProvider router={router} />
      </AppProviders>,
    );
    await loaded();
    const cached = () =>
      queryClient.getQueryCache().findAll({ queryKey: ['analytics'] });
    expect(cached()).toHaveLength(1);
    expect(cached()[0]?.queryKey).toEqual([
      'analytics',
      'overview',
      {
        range: {
          kind: 'custom',
          from: '2026-03-01',
          to: '2026-03-07',
          bucket: 'day',
          timezone: 'utc',
        },
      },
    ]);

    await user.click(screen.getByRole('button', { name: 'Log out' }));
    expect(
      await screen.findByRole('button', { name: /sign in/i }),
    ).toBeInTheDocument();
    expect(cached()).toHaveLength(0);
    expect(screen.queryByTestId('metric-value')).not.toBeInTheDocument();
  });
});

describe('/admin/analytics/overview', () => {
  it('covers traffic, identities, top lists and the security summary', async () => {
    renderApp(`/admin/analytics/overview${WEEK_URL}`);
    await loaded();
    expect(
      screen.getByRole('heading', { level: 1, name: 'Analytics Overview' }),
    ).toBeInTheDocument();
    expect(overviewRequests()).toEqual([
      { from: String(FROM), to: String(TO), bucket: 'day', timezone: 'UTC' },
    ]);

    const names = (label: string) =>
      within(screen.getByRole('group', { name: label }))
        .getAllByRole('group')
        .map((card) => card.getAttribute('aria-label'));

    const traffic = screen.getByRole('region', { name: 'Traffic volume' });
    expect(names('Traffic metrics')).toEqual([
      'Total redirects',
      'Successful redirects',
      'Failed redirects',
      'Active URL pairs',
    ]);
    expect(metricValue('Total redirects')).toBe('139');
    expect(
      within(traffic).getByRole('figure', { name: 'Redirects over time' }),
    ).toBeInTheDocument();

    // Identity and security render their honest zero-state for now.
    expect(names('Identity metrics')).toEqual([
      'Unique visitor profiles',
      'Unique fingerprints',
      'Unique IPs',
    ]);
    expect(names('Security metrics')).toEqual([
      'Suspicious events',
      'Bot-like events',
      'Tampering events',
      'Fingerprint regeneration attempts',
    ]);
    const identities = screen.getByRole('region', {
      name: 'Unique identities',
    });
    expect(within(identities).getAllByText('Not collected yet')).toHaveLength(
      3,
    );
    const security = screen.getByRole('region', { name: 'Security summary' });
    expect(metric('Tampering events')).toHaveAttribute(
      'data-state',
      'not-collected',
    );
    expect(
      within(security).getByRole('heading', {
        name: 'Recent suspicious events',
      }),
    ).toBeInTheDocument();

    const lists = screen.getByRole('region', {
      name: 'Top links and referrers',
    });
    expect(
      within(lists).getByRole('heading', { name: 'Top URL pairs' }),
    ).toBeInTheDocument();
    expect(
      within(lists).getByRole('heading', { name: 'Top referrers' }),
    ).toBeInTheDocument();
    expect(within(lists).getAllByText('Not available yet')).toHaveLength(2);
  });

  it('shows security numbers once tracking reports them', async () => {
    mockAnalytics.setTracking(true);
    mockAnalytics.respondWith((range) =>
      makeOverview(range, {
        totals: {
          unique_ips: 40,
          suspicious_events: 7,
          bot_events: 3,
          tampering_events: 2,
          fingerprint_regeneration_attempts: 1,
        },
        suspicious: [{ bucket_start: FROM, count: 7 }],
      }),
    );
    renderApp(`/admin/analytics/overview${WEEK_URL}`);
    await loaded();
    expect(metricValue('Suspicious events')).toBe('7');
    expect(metricValue('Bot-like events')).toBe('3');
    expect(metricValue('Tampering events')).toBe('2');
    expect(metricValue('Fingerprint regeneration attempts')).toBe('1');
    expect(metricValue('Unique visitor profiles')).toBe('0');
    expect(
      screen.getByRole('figure', { name: 'Suspicious events over time' }),
    ).toBeInTheDocument();
    expect(
      screen.getByText('No suspicious events to list'),
    ).toBeInTheDocument();
  });

  it('shares the dashboard result: navigating between the pages does not refetch', async () => {
    const user = userEvent.setup();
    const { router } = renderApp(`/admin/dashboard${WEEK_URL}`);
    await loaded();
    expect(overviewRequests()).toHaveLength(1);

    await user.click(screen.getByRole('link', { name: 'Analytics Overview' }));
    expect(
      await screen.findByRole('heading', {
        level: 1,
        name: 'Analytics Overview',
      }),
    ).toBeInTheDocument();
    expect(metricValue('Total redirects')).toBe('139');
    // The global range travelled with the navigation.
    expect(router.history.location.search).toContain('from=2026-03-01');
    expect(overviewRequests()).toHaveLength(1);
  });

  it('renders zero-state sections for an empty database', async () => {
    // A fresh deployment: zero redirects, `tracking: {available: false}`.
    mockAnalytics.empty();
    renderApp(`/admin/analytics/overview${WEEK_URL}`);
    await loaded();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(metricValue('Total redirects')).toBe('0');
    expect(metricValue('Active URL pairs')).toBe('0');
    for (const name of ['Unique IPs', 'Tampering events']) {
      expect(metric(name)).toHaveAttribute('data-state', 'not-collected');
      expect(
        within(metric(name)).getByText('Not collected yet'),
      ).toBeInTheDocument();
    }
    expect(screen.getByText('No redirects in this range')).toBeInTheDocument();
  });

  it('shows measured zeros for an empty range once tracking is collected', async () => {
    mockAnalytics.empty();
    mockAnalytics.setTracking(true);
    renderApp(`/admin/analytics/overview${WEEK_URL}`);
    await loaded();
    expect(metricValue('Unique IPs')).toBe('0');
    expect(metricValue('Tampering events')).toBe('0');
    expect(screen.queryByText('Not collected yet')).not.toBeInTheDocument();
  });
});
