import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import { DEFAULT_DEBOUNCE_MS } from '../components/ui/DebouncedInput';
import { FAKE_TIME_TEST_TIMEOUT_MS, installFakeTime } from '../test/fakeTime';
import { apiPath } from '../test/msw/handlers';
import { mockLinkAnalytics } from '../test/msw/linkAnalytics';
import {
  apiErrorResponse,
  MOCK_MUTATION_RETRY_AFTER_SECONDS,
  MOCK_RETRY_AFTER_SECONDS,
  mockBackend,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { makeUrlPair, mockUrlPairs } from '../test/msw/urlPairs';
import { renderApp } from '../test/renderApp';

const API = '/admin/api/v1';
const DETAIL = `${API}/url-pairs/promo`;
const ANALYTICS = `${API}/analytics/links/promo`;
const XSS = '<img src=x onerror=alert(1)>';
// A synthetic surrogate id (32 lowercase hex digits).
const VISITOR_ID = `a1${'0'.repeat(29)}7`;
// Built from code points so the source holds no invisible characters.
const RLO = String.fromCharCode(0x202e);

vi.setConfig({ testTimeout: 20_000 });

function seed(overrides: Parameters<typeof makeUrlPair>[1] = {}): void {
  mockUrlPairs.seed([
    makeUrlPair(1, {
      slug: 'promo',
      short_url: 'https://sho.rt/promo',
      tags: ['spring', 'email'],
      metadata: { owner: 'growth' },
      campaign: { name: 'launch', source: 'newsletter' },
      ...overrides,
    }),
  ]);
}

async function openDetail(
  path = '/admin/url-pairs/promo',
  as?: 'read-only',
) {
  const view = renderApp(path, as === undefined ? {} : { as });
  await screen.findByRole('region', { name: 'Link' });
  return view;
}

function queryOf(path: string): Record<string, string>[] {
  return mockBackend
    .requestsTo('GET', path)
    .map((entry) =>
      Object.fromEntries(new URLSearchParams(entry.path.split('?')[1] ?? '')),
    );
}

function lastQuery(path: string): Record<string, string> {
  const all = queryOf(path);
  return all[all.length - 1] ?? {};
}

async function openEditForm(): Promise<HTMLElement> {
  await userEvent.click(screen.getByRole('button', { name: 'Edit' }));
  return screen.findByRole('form', { name: 'Edit link promo' });
}

describe('link detail: addressing', () => {
  it('shows an invalid-link state for a malformed slug without calling the API', async () => {
    renderApp('/admin/url-pairs/a%2Fb');
    expect(
      await screen.findByRole('heading', { level: 1, name: 'Invalid link' }),
    ).toBeInTheDocument();
    expect(
      screen.getByText('This is not a valid link address'),
    ).toBeInTheDocument();
    // Only the session check went out.
    expect(
      mockBackend.requests.filter((entry) => !entry.path.endsWith('/auth/me')),
    ).toEqual([]);
  });

  it.each(['ab', '-abc', 'a.b.c', 'x'.repeat(65)])(
    'treats %s as invalid, on both routes',
    async (slug) => {
      renderApp(`/admin/analytics/links/${slug}`);
      await screen.findByRole('heading', { level: 1, name: 'Invalid link' });
      expect(
        mockBackend.requests.filter(
          (entry) => !entry.path.endsWith('/auth/me'),
        ),
      ).toEqual([]);
    },
  );

  it('shows a not-found state for an unknown slug and asks for nothing else', async () => {
    seed();
    renderApp('/admin/url-pairs/missing');
    expect(await screen.findByText('Link not found')).toBeInTheDocument();
    expect(screen.getByText(/No link has the short code missing/)).toBeInTheDocument();
    expect(
      mockBackend.requests
        .filter((entry) => !entry.path.endsWith('/auth/me'))
        .map((entry) => entry.path),
    ).toEqual([`${API}/url-pairs/missing`]);
  });

  it('renders the same page under /analytics/links/{slug}', async () => {
    seed();
    await openDetail('/admin/analytics/links/promo');
    expect(
      screen.getByRole('heading', { level: 1, name: 'Link promo' }),
    ).toBeInTheDocument();
    expect(await screen.findByRole('group', { name: 'Link metrics' })).toBeInTheDocument();
  });
});

describe('link detail: untrusted strings', () => {
  it('renders hostile values as text, makes hidden characters visible and copies the raw value', async () => {
    const user = userEvent.setup();
    const target = `https://evil.example/${RLO}gnp.exe`;
    seed({
      url: target,
      short_url: 'javascript:alert(1)',
      tags: [XSS],
      metadata: { note: XSS },
      campaign: { name: XSS },
    });
    mockLinkAnalytics.seedEventsVerbatim([
      {
        event_id: 'evt_x',
        occurred_at: '2026-11-30T12:00:00Z',
        status_code: 302,
        domain: XSS,
        referrer: 'javascript:alert(2)',
        user_agent: XSS,
      },
    ]);
    mockLinkAnalytics.seedReferrersVerbatim([{ referrer: XSS, count: 3 }]);
    await openDetail();
    const events = await screen.findByRole('table', {
      name: 'Recent redirect events',
    });
    await screen.findByRole('table', { name: 'Referrers' });

    // Literal text everywhere; nothing became an element.
    expect(screen.getAllByText(XSS).length).toBeGreaterThanOrEqual(6);
    expect(within(events).getByText('javascript:alert(2)')).toBeInTheDocument();
    expect(document.querySelector('img')).toBeNull();
    expect(document.querySelector('script')).toBeNull();

    // The bidi override is shown, in the text and in the tooltip.
    const shown = 'https://evil.example/<U+202E>gnp.exe';
    expect(screen.getByText(shown)).toHaveAttribute('title', shown);

    // No anchor is built from any of it; the short URL is copy-only.
    expect(
      screen.queryByRole('link', { name: /Open short link/ }),
    ).not.toBeInTheDocument();
    for (const link of screen.getAllByRole('link')) {
      const href = (link.getAttribute('href') ?? '').toLowerCase();
      expect(href).not.toContain('javascript:');
      expect(href).not.toContain('evil.example');
      expect(href).not.toContain('onerror');
    }

    await user.click(screen.getByRole('button', { name: 'Copy target URL' }));
    await expect(navigator.clipboard.readText()).resolves.toBe(target);
  });

  it('offers "Open short link" for an http(s) short URL only, in a new tab', async () => {
    seed();
    await openDetail();
    const link = screen.getByRole('link', {
      name: 'Open short link promo in a new tab',
    });
    expect(link).toHaveAttribute('href', 'https://sho.rt/promo');
    expect(link).toHaveAttribute('target', '_blank');
    expect(link).toHaveAttribute('rel', 'noopener noreferrer');
  });
});

describe('link detail: analytics', () => {
  it('sends each route exactly its declared parameters, bound to the global range', async () => {
    seed();
    await openDetail('/admin/url-pairs/promo?range=7d&bucket=day');
    await screen.findByRole('table', { name: 'Recent redirect events' });
    await screen.findByRole('table', { name: 'Referrers' });
    await screen.findByRole('group', { name: 'Link metrics' });
    await waitFor(() => {
      expect(queryOf(`${ANALYTICS}/timeseries`)).toHaveLength(1);
    });

    const summary = lastQuery(ANALYTICS);
    expect(Object.keys(summary).sort()).toEqual(['from', 'to']);
    expect(Number(summary.to) - Number(summary.from)).toBe(7 * 86_400);
    expect(Number(summary.to)).toBeLessThanOrEqual(4_000_000_000);

    expect(Object.keys(lastQuery(`${ANALYTICS}/timeseries`)).sort()).toEqual([
      'bucket',
      'from',
      'to',
    ]);
    expect(lastQuery(`${ANALYTICS}/timeseries`).bucket).toBe('day');
    expect(Object.keys(lastQuery(`${ANALYTICS}/referrers`)).sort()).toEqual([
      'from',
      'page',
      'page_size',
      'to',
    ]);
    expect(lastQuery(`${ANALYTICS}/events`)).toMatchObject({
      page: '1',
      page_size: '25',
    });
    expect(Object.keys(lastQuery(`${ANALYTICS}/events`)).sort()).toEqual([
      'from',
      'page',
      'page_size',
      'to',
    ]);
    // Detail and analytics only: one request each, nothing undeclared.
    expect(queryOf(DETAIL)).toEqual([{}]);
    // The visitor route takes no time range: paging only.
    await waitFor(() => {
      expect(queryOf(`${ANALYTICS}/visitors`)).toEqual([
        { page: '1', page_size: '25' },
      ]);
    });
  });

  it('pages the events table on the server and has no sortable or visitor-id column', async () => {
    seed();
    const { router } = await openDetail();
    const table = await screen.findByRole('table', {
      name: 'Recent redirect events',
    });
    const headers = within(table)
      .getAllByRole('columnheader')
      .map((header) => header.textContent);
    expect(headers).toEqual([
      'Time',
      'Status',
      'Domain',
      'Referring site',
      'User agent',
    ]);
    expect(table.textContent).not.toMatch(/client_id_hash|client id/i);
    expect(within(table).queryByRole('button')).not.toBeInTheDocument();
    for (const header of within(table).getAllByRole('columnheader')) {
      expect(header).not.toHaveAttribute('aria-sort');
    }

    const section = screen.getByRole('region', {
      name: 'Recent redirect events',
    });
    expect(within(section).getAllByText('Showing 1–25 of 60')).not.toHaveLength(0);
    await userEvent.click(
      within(
        within(section).getByRole('navigation', {
          name: 'Recent redirect events pagination',
        }),
      ).getByRole('button', { name: 'Next' }),
    );
    await waitFor(() => {
      expect(lastQuery(`${ANALYTICS}/events`).page).toBe('2');
    });
    expect(
      Object.keys(lastQuery(`${ANALYTICS}/events`)).sort(),
    ).toEqual(['from', 'page', 'page_size', 'to']);
    expect(
      new URLSearchParams(router.history.location.search).get('ev_page'),
    ).toBe('2');
    // The other tables kept their own page.
    expect(lastQuery(`${ANALYTICS}/referrers`).page).toBe('1');
  });

  it('filters events by exact status code, debounced, as status_code', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    seed();
    // The page loads on the real clock (first paint, module loading and
    // six requests take as long as the machine needs); only the typing
    // and the debounce window below run on the fake one.
    const { router } = renderApp('/admin/url-pairs/promo?ev_page=2');
    await screen.findByRole('table', { name: 'Recent redirect events' });
    await waitFor(() => {
      expect(lastQuery(`${ANALYTICS}/events`).page).toBe('2');
    });
    const { user, advance, until } = installFakeTime();
    const before = queryOf(`${ANALYTICS}/events`).length;

    const field = screen.getByLabelText('Status code');
    await user.type(field, '40');
    await advance(10 * DEFAULT_DEBOUNCE_MS);
    // Not a status code: flagged, nothing sent.
    expect(field).toHaveAttribute('aria-invalid', 'true');
    expect(queryOf(`${ANALYTICS}/events`)).toHaveLength(before);

    await user.type(field, '4');
    await advance(DEFAULT_DEBOUNCE_MS);
    await until(() => {
      expect(queryOf(`${ANALYTICS}/events`)).toHaveLength(before + 1);
    });
    expect(lastQuery(`${ANALYTICS}/events`)).toMatchObject({
      status_code: '404',
      page: '1',
      page_size: '25',
    });
    expect(Object.keys(lastQuery(`${ANALYTICS}/events`)).sort()).toEqual([
      'from',
      'page',
      'page_size',
      'status_code',
      'to',
    ]);
    const search = new URLSearchParams(router.history.location.search);
    expect(search.get('ev_status')).toBe('404');
    expect(search.get('ev_page')).toBeNull();
    await until(() => {
      const section = screen.getByRole('region', {
        name: 'Recent redirect events',
      });
      expect(within(section).getAllByText('Showing 1–15 of 15')).not.toHaveLength(0);
    });
  });

  it('shows tracking-fed numbers and the visitor list as "Not collected yet", never as zero', async () => {
    seed();
    mockLinkAnalytics.setTracking(false);
    await openDetail();
    const metrics = await screen.findByRole('group', { name: 'Link metrics' });

    // 60 fixture events, all inside the default 24 hours.
    expect(
      within(
        within(metrics).getByRole('group', { name: 'Redirects in range' }),
      ).getByTestId('metric-value'),
    ).toHaveTextContent('60');
    for (const label of [
      'Unique visitors',
      'Unique fingerprints',
      'Unique IPs',
      'Suspicious share (%)',
    ]) {
      const card = within(metrics).getByRole('group', { name: label });
      expect(card).toHaveAttribute('data-state', 'not-collected');
      expect(card).toHaveTextContent('Not collected yet');
      expect(within(card).queryByTestId('metric-value')).not.toBeInTheDocument();
    }
    // The visitor route states it itself: asked once, answered
    // `tracking.available: false`, shown as "Not collected yet" - not as
    // an empty table that would read "no visitors".
    const visitors = await screen.findByRole('region', {
      name: 'Visitor profiles',
    });
    expect(within(visitors).getByText('Not collected yet')).toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Visitor profiles' }),
    ).not.toBeInTheDocument();
    expect(
      screen.queryByText('No visitors recorded for this link'),
    ).not.toBeInTheDocument();
    expect(queryOf(`${ANALYTICS}/visitors`)).toEqual([
      { page: '1', page_size: '25' },
    ]);
  });

  it('takes "collected" from the summary flag alone, never from the numbers', async () => {
    seed();
    mockLinkAnalytics.setTracking(false);
    mockLinkAnalytics.overrideSummary({ unique_visitors: 9, suspicious_pct: 40 });
    await openDetail();
    const metrics = await screen.findByRole('group', { name: 'Link metrics' });
    for (const label of ['Unique visitors', 'Suspicious share (%)']) {
      expect(
        within(metrics).getByRole('group', { name: label }),
      ).toHaveAttribute('data-state', 'not-collected');
    }
    expect(metrics).not.toHaveTextContent('40%');
  });

  it('refuses a summary without the tracking flag instead of guessing', async () => {
    seed();
    server.use(
      http.get(apiPath('/analytics/links/:slug'), () =>
        HttpResponse.json({
          slug: 'promo',
          url: 'https://example.com/',
          status: 'active',
          created_at: '2026-01-01T00:00:00Z',
          updated_at: '2026-01-01T00:00:00Z',
          redirects: 3,
          unique_visitors: 0,
          unique_fingerprints: 0,
          unique_ips: 0,
          suspicious_pct: 0,
          last_redirect: null,
        }),
      ),
    );
    await openDetail();
    const summary = screen.getByRole('region', { name: 'Summary' });
    expect(
      await within(summary).findByText('Unexpected response'),
    ).toBeInTheDocument();
    expect(
      screen.queryByRole('group', { name: 'Link metrics' }),
    ).not.toBeInTheDocument();
  });

  it('labels redirects with the range and the last redirect as all-time', async () => {
    seed();
    const now = Math.floor(Date.now() / 1000);
    const event = (id: string, age: number) => ({
      event_id: id,
      occurred_at: now - age,
      status_code: 302,
      domain: 'sho.rt',
      referrer: '',
      user_agent: 'TestAgent/1',
    });
    mockLinkAnalytics.seedEvents([
      event('evt_1', 600),
      event('evt_2', 1200),
      event('evt_3', 3 * 86_400),
    ]);
    await openDetail();
    const metrics = await screen.findByRole('group', { name: 'Link metrics' });
    const redirects = () =>
      within(
        within(metrics).getByRole('group', { name: 'Redirects in range' }),
      ).getByTestId('metric-value');
    // Two of the three events are inside the default 24 hours ...
    expect(redirects()).toHaveTextContent('2');
    expect(
      within(metrics).queryByRole('group', { name: 'Redirects' }),
    ).not.toBeInTheDocument();
    const summary = screen.getByRole('region', { name: 'Summary' });
    expect(summary).toHaveTextContent(/Data for .+ – .+/);
    expect(summary).toHaveTextContent(
      'Last redirect (all time, whatever the range):',
    );

    // ... and all three in the last seven days: the number follows the
    // range, unlike the lifetime figure of the list (10 for this fixture).
    await userEvent.selectOptions(
      screen.getAllByLabelText('Time range')[0] as HTMLElement,
      '7d',
    );
    await waitFor(() => {
      expect(redirects()).toHaveTextContent('3');
    });
    expect(mockUrlPairs.all[0]?.stats.total_redirects).toBe(10);
  });

  it('shows referring sites (origin only), "Direct / none" for an empty one, and a note when truncated', async () => {
    seed();
    // As the traffic carried them: the server keeps the origin, merges
    // what then coincides and counts a non-http(s) referrer as direct.
    mockLinkAnalytics.seedReferrers([
      { referrer: '', count: 20 },
      { referrer: 'https://news.example/story?x=1#f', count: 5 },
      { referrer: 'https://news.example/other', count: 2 },
      { referrer: 'android-app://com.example.app', count: 1 },
    ]);
    const view = await openDetail();
    const table = await screen.findByRole('table', { name: 'Referrers' });
    expect(
      Array.from(table.querySelectorAll('tbody tr'), (row) =>
        Array.from(row.querySelectorAll('td'), (cell) => cell.textContent)
          .slice(0, 2)
          .join(' | '),
      ),
    ).toEqual([
      'Direct / none | 21',
      'https://news.example | 7',
    ]);
    expect(table.textContent).not.toMatch(/story|other|x=1|android-app/);
    expect(
      within(table)
        .getAllByRole('columnheader')
        .map((header) => header.textContent),
    ).toEqual(['Referring site', 'Redirects (in range)', 'Actions']);
    expect(within(table).queryByRole('link')).not.toBeInTheDocument();
    expect(document.querySelector('img')).toBeNull();
    expect(screen.queryByRole('note')).not.toBeInTheDocument();
    view.unmount();

    mockLinkAnalytics.setReferrersTruncated(true);
    await openDetail();
    expect(await screen.findByRole('note')).toHaveTextContent(
      /based on the most recent 50,000 redirect events and at most 1,000 distinct referrers/,
    );
  });

  it('shows an admin measured tracking numbers and the visitors, linked by surrogate id', async () => {
    seed();
    mockLinkAnalytics.setTracking(true);
    mockLinkAnalytics.overrideSummary({ unique_visitors: 7, suspicious_pct: 12.5 });
    mockLinkAnalytics.seedVisitors([
      {
        visitor_id: VISITOR_ID,
        first_seen_at: '2026-11-01T10:00:00Z',
        last_seen_at: '2026-11-02T10:00:00Z',
        redirect_count: 4,
        risk_level: 'high',
      },
    ]);
    await openDetail();
    const metrics = await screen.findByRole('group', { name: 'Link metrics' });
    expect(
      within(within(metrics).getByRole('group', { name: 'Unique visitors' })).getByTestId(
        'metric-value',
      ),
    ).toHaveTextContent('7');
    // A measured zero is a zero.
    expect(
      within(within(metrics).getByRole('group', { name: 'Unique IPs' })).getByTestId(
        'metric-value',
      ),
    ).toHaveTextContent('0');
    expect(
      within(metrics).getByRole('group', { name: 'Suspicious share (%)' }),
    ).toHaveTextContent('12.5% of tracked events');

    const table = await screen.findByRole('table', { name: 'Visitor profiles' });
    // Shortened for display; the full id is in the link and the copy
    // action only.
    const link = within(table).getByRole('link', {
      name: `Visitor profile ${VISITOR_ID.slice(0, 8)}…`,
    });
    expect(link).toHaveTextContent(`${VISITOR_ID.slice(0, 8)}…`);
    expect(link).toHaveAttribute(
      'href',
      `/admin/visitor-profiles/${VISITOR_ID}`,
    );
    expect(table).not.toHaveTextContent(VISITOR_ID);
    expect(within(table).getByText('High risk')).toBeInTheDocument();
    expect(queryOf(`${ANALYTICS}/visitors`)).toEqual([
      { page: '1', page_size: '25' },
    ]);
    // Rendering and hovering the link asks for nothing about the visitor.
    await userEvent.hover(link);
    expect(
      mockBackend.requests.filter((entry) =>
        entry.path.includes('/visitor-profiles'),
      ),
    ).toEqual([]);
  });

  it('refuses a visitor row that carries a digest instead of a surrogate id', async () => {
    seed();
    mockLinkAnalytics.setTracking(true);
    server.use(
      http.get(apiPath('/analytics/links/:slug/visitors'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          items: [
            {
              visitor_id: VISITOR_ID,
              visitor_id_hash: 'ab'.repeat(32),
              first_seen_at: '2026-11-01T10:00:00Z',
              last_seen_at: '2026-11-02T10:00:00Z',
              redirect_count: 4,
              risk_level: 'high',
            },
          ],
          total: 1,
          page: 1,
          page_size: 25,
          tracking: { available: true },
        });
      }),
    );
    await openDetail();
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Visitor profiles' }),
    ).not.toBeInTheDocument();
    expect(document.body).not.toHaveTextContent('ab'.repeat(32));
  });

  it('shows a read-only user the aggregate count only and sends no visitors request', async () => {
    seed();
    mockLinkAnalytics.setTracking(true);
    mockLinkAnalytics.overrideSummary({ unique_visitors: 7 });
    mockLinkAnalytics.seedVisitors([
      {
        visitor_id: VISITOR_ID,
        first_seen_at: '2026-11-01T10:00:00Z',
        last_seen_at: '2026-11-02T10:00:00Z',
        redirect_count: 4,
        risk_level: 'high',
      },
    ]);
    await openDetail('/admin/url-pairs/promo', 'read-only');
    const metrics = await screen.findByRole('group', { name: 'Link metrics' });
    expect(
      within(
        within(metrics).getByRole('group', { name: 'Unique visitors' }),
      ).getByTestId('metric-value'),
    ).toHaveTextContent('7');

    const visitors = screen.getByRole('region', { name: 'Visitor profiles' });
    expect(visitors).toHaveTextContent(/available to administrators only/);
    expect(visitors).toHaveTextContent(/unique visitors of this link is in the summary/);
    // A statement, not an error; and no list.
    expect(within(visitors).queryByRole('alert')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Visitor profiles' }),
    ).not.toBeInTheDocument();
    await screen.findByRole('table', { name: 'Recent redirect events' });
    expect(queryOf(`${ANALYTICS}/visitors`)).toEqual([]);
    expect(document.body).not.toHaveTextContent(VISITOR_ID.slice(0, 8));
  });

  it('falls back to the administrators-only note when the server refuses the list', async () => {
    seed();
    mockLinkAnalytics.setTracking(true);
    // The hint says Admin, the route says no (demoted elsewhere).
    server.use(
      http.get(apiPath('/analytics/links/:slug/visitors'), ({ request }) => {
        mockBackend.record(request);
        return apiErrorResponse(403, 'not_authorized', 'permission denied');
      }),
    );
    await openDetail();
    await screen.findByText(/available to administrators only/);
    const visitors = screen.getByRole('region', { name: 'Visitor profiles' });
    expect(visitors).toHaveTextContent(/available to administrators only/);
    expect(within(visitors).queryByRole('alert')).not.toBeInTheDocument();
    await screen.findByRole('table', { name: 'Recent redirect events' });
    // The session was re-read, and the refused list is not asked for again.
    await waitFor(() => {
      expect(
        mockBackend.requestsTo('GET', `${API}/auth/me`).length,
      ).toBeGreaterThanOrEqual(2);
    });
    expect(queryOf(`${ANALYTICS}/visitors`)).toHaveLength(1);
  });

  it('keeps the earlier summary, labelled with its own range, when a new range is rate limited', async () => {
    seed();
    await openDetail();
    const metrics = await screen.findByRole('group', { name: 'Link metrics' });
    await screen.findByRole('table', { name: 'Recent redirect events' });
    await waitFor(() => {
      expect(queryOf(`${ANALYTICS}/timeseries`)).toHaveLength(1);
    });
    expect(screen.queryByText('Earlier data')).not.toBeInTheDocument();

    mockBackend.rateLimitReads();
    await userEvent.selectOptions(
      screen.getAllByLabelText('Time range')[0] as HTMLElement,
      '7d',
    );

    const summary = screen.getByRole('region', { name: 'Summary' });
    const alert = await within(summary).findByRole('alert');
    expect(alert).toHaveTextContent('Too many requests: showing earlier data');
    expect(alert).toHaveTextContent(
      `Try again in ${String(MOCK_RETRY_AFTER_SECONDS)} s.`,
    );
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    expect(within(summary).getByText('Earlier data')).toBeInTheDocument();
    // The numbers are still there, dimmed.
    expect(
      within(
        within(metrics).getByRole('group', { name: 'Redirects in range' }),
      ).getByTestId('metric-value'),
    ).toHaveClass('opacity-60');

    mockBackend.rateLimitReads(0);
    await userEvent.click(within(alert).getByRole('button', { name: 'Try again' }));
    await waitFor(() => {
      expect(within(summary).queryByRole('alert')).not.toBeInTheDocument();
    });
    expect(within(summary).queryByText('Earlier data')).not.toBeInTheDocument();
  });
});

describe('link detail: read-only user', () => {
  it('gets the whole page without any mutation control', async () => {
    seed();
    await openDetail('/admin/url-pairs/promo', 'read-only');
    await screen.findByRole('group', { name: 'Link metrics' });
    await screen.findByRole('table', { name: 'Recent redirect events' });
    expect(
      screen.queryByRole('button', { name: /^(Edit|Disable|Enable|Save|Delete)/ }),
    ).not.toBeInTheDocument();
    expect(
      screen.queryByRole('form', { name: /Edit link/ }),
    ).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Copy target URL' })).toBeInTheDocument();
  });
});

describe('link detail: enable and disable', () => {
  it('disables through the dialog and shows the status only once confirmed', async () => {
    seed();
    await openDetail();
    const card = screen.getByRole('region', { name: 'Link' });
    const release = mockUrlPairs.holdPatches();
    const trigger = screen.getByRole('button', { name: 'Disable promo' });
    await userEvent.click(trigger);
    await userEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', {
        name: 'Disable link',
      }),
    );
    await waitFor(() => {
      expect(mockBackend.requestsTo('PATCH', DETAIL)).toHaveLength(1);
    });
    expect(within(card).getByText('active')).toBeInTheDocument();
    expect(within(card).queryByText('disabled')).not.toBeInTheDocument();

    release();
    expect(await screen.findByText('Link promo disabled.')).toBeInTheDocument();
    expect(within(card).getByText('disabled')).toBeInTheDocument();
    expect(mockUrlPairs.patches).toEqual([
      { slug: 'promo', body: { enabled: false }, status: 200 },
    ]);
    // The detail was read again after the change.
    expect(mockBackend.requestsTo('GET', DETAIL).length).toBeGreaterThan(1);
    // The opener is now "Enable": focus went back to that control.
    expect(screen.getByRole('button', { name: 'Enable promo' })).toHaveFocus();
  });

  it('shows a forced 403 as not permitted and keeps the state', async () => {
    seed();
    await openDetail();
    server.use(
      http.patch(apiPath('/url-pairs/:slug'), () =>
        apiErrorResponse(403, 'not_authorized', 'permission denied'),
      ),
    );
    await userEvent.click(screen.getByRole('button', { name: 'Disable promo' }));
    const dialog = screen.getByRole('dialog');
    await userEvent.click(
      within(dialog).getByRole('button', { name: 'Disable link' }),
    );
    const alert = await within(dialog).findByRole('alert');
    expect(alert).toHaveTextContent('Your role does not permit this.');
    expect(
      within(screen.getByRole('region', { name: 'Link' })).getByText('active'),
    ).toBeInTheDocument();
  });
});

describe('link detail: edit form', () => {
  it('has no control for the immutable fields', async () => {
    seed();
    await openDetail();
    const form = await openEditForm();
    const names = [
      ...within(form).getAllByRole('textbox'),
      ...within(form).getAllByRole('combobox'),
    ].map((control) => control.getAttribute('aria-label') ?? control.id);
    expect(within(form).getAllByRole('textbox')).toHaveLength(8);
    expect(names).toHaveLength(9);
    for (const label of [/short code/i, /slug/i, /target/i, /^url$/i, /redirect type/i]) {
      expect(within(form).queryByLabelText(label)).not.toBeInTheDocument();
    }
    expect(form).toHaveTextContent(
      'Short code, target URL and redirect type cannot be changed.',
    );
  });

  it('reads the link again before opening and shows the fresh values', async () => {
    seed();
    await openDetail();
    expect(mockBackend.requestsTo('GET', DETAIL)).toHaveLength(1);
    // Another operator edits the link meanwhile.
    mockUrlPairs.replace('promo', {
      tags: ['changed-elsewhere'],
      updated_at: '2026-06-01T00:00:00Z',
    });

    const form = await openEditForm();
    expect(mockBackend.requestsTo('GET', DETAIL)).toHaveLength(2);
    expect(within(form).getByLabelText('Tags')).toHaveValue('changed-elsewhere');
    expect(within(form).getByRole('status')).toHaveTextContent(
      'This link was changed after the page loaded.',
    );
    expect(form).toHaveTextContent(/Last updated/);
  });

  it('does not flag a change when the fresh read matches what was shown', async () => {
    seed();
    await openDetail();
    const form = await openEditForm();
    expect(within(form).getByLabelText('Tags')).toHaveValue('spring, email');
    expect(within(form).getByLabelText('Metadata')).toHaveValue('owner=growth');
    expect(within(form).getByLabelText('Campaign name')).toHaveValue('launch');
    expect(within(form).queryByRole('status')).not.toBeInTheDocument();
  });

  it('cannot submit an unchanged form', async () => {
    seed();
    await openDetail();
    const form = await openEditForm();
    const save = within(form).getByRole('button', { name: 'Save changes' });
    expect(save).toHaveAttribute('aria-disabled', 'true');
    expect(save).toHaveAccessibleDescription('No changes to save.');
    // The server records the names of the fields a save changed and no
    // more: the form promises no audit entry, log or history of a save.
    expect(form.textContent).not.toMatch(/audit|logged|recorded|history/i);
    await userEvent.click(save);
    await userEvent.type(within(form).getByLabelText('Tags'), '{Enter}');
    expect(mockBackend.requestsTo('PATCH', DETAIL)).toHaveLength(0);
  });

  it('sends only the changed fields and shows them once the server confirmed', async () => {
    seed();
    await openDetail();
    const form = await openEditForm();
    const tags = within(form).getByLabelText('Tags');
    await userEvent.clear(tags);
    await userEvent.type(tags, 'spring, email, q4');
    const release = mockUrlPairs.holdPatches();
    const save = within(form).getByRole('button', { name: 'Save changes' });
    expect(save).toHaveAttribute('aria-disabled', 'false');
    await userEvent.dblClick(save);

    await waitFor(() => {
      expect(
        within(form).getByRole('button', { name: 'Saving…' }),
      ).toHaveAttribute('aria-disabled', 'true');
    });
    const card = screen.getByRole('region', { name: 'Link' });
    expect(within(card).queryByText('q4')).not.toBeInTheDocument();

    release();
    expect(
      await screen.findByText('Changes to link promo saved.'),
    ).toBeInTheDocument();
    expect(
      screen.queryByRole('form', { name: /Edit link/ }),
    ).not.toBeInTheDocument();
    expect(within(card).getByText('q4')).toBeInTheDocument();
    expect(mockUrlPairs.patches).toEqual([
      {
        slug: 'promo',
        body: { tags: ['spring', 'email', 'q4'] },
        status: 200,
      },
    ]);
    expect(mockBackend.requestsTo('PATCH', DETAIL)).toHaveLength(1);
    // Untouched fields were not rewritten.
    const stored = mockUrlPairs.all[0];
    expect(stored?.metadata).toEqual({ owner: 'growth' });
    expect(stored?.campaign).toEqual({ name: 'launch', source: 'newsletter' });
  });

  it('sends metadata, a cleared campaign and a new expiry when those change', async () => {
    seed();
    await openDetail();
    const form = await openEditForm();
    await userEvent.type(within(form).getByLabelText('Metadata'), '\nteam=web');
    await userEvent.clear(within(form).getByLabelText('Campaign name'));
    await userEvent.clear(within(form).getByLabelText('Campaign source'));
    await userEvent.selectOptions(within(form).getByLabelText('Expiry'), 'set');
    await userEvent.type(
      within(form).getByLabelText('New expiry (UTC)'),
      '2099-01-31T00:00:00Z',
    );
    await userEvent.click(within(form).getByRole('button', { name: 'Save changes' }));
    await screen.findByText('Changes to link promo saved.');
    expect(mockUrlPairs.patches[0]?.body).toEqual({
      metadata: { owner: 'growth', team: 'web' },
      campaign: null,
      expires_at: '2099-01-31T00:00:00Z',
    });
  });

  function optionsOf(select: HTMLElement): [string, string][] {
    return within(select)
      .getAllByRole('option')
      .map((option) => [
        (option as HTMLOptionElement).value,
        option.textContent,
      ]);
  }

  it('shows "Never" for a link without expiry and offers nothing to remove', async () => {
    seed();
    await openDetail();
    const card = screen.getByRole('region', { name: 'Link' });
    expect(within(card).getByText('Never')).toBeInTheDocument();
    const form = await openEditForm();
    const mode = within(form).getByLabelText('Expiry');
    expect(mode).toHaveValue('keep');
    expect(mode).toHaveAccessibleDescription('Current expiry: none');
    expect(optionsOf(mode)).toEqual([
      ['keep', 'Keep: never expires'],
      ['set', 'Set an expiry'],
    ]);
    await userEvent.selectOptions(mode, 'set');
    expect(within(form).getByLabelText('New expiry (UTC)')).toHaveValue('');
  });

  it('prefills the current expiry, sends it only when changed, and shows the saved value again', async () => {
    seed({ expires_at: '2090-05-06T07:08:09Z' });
    await openDetail();
    const card = screen.getByRole('region', { name: 'Link' });
    expect(within(card).queryByText('Never')).not.toBeInTheDocument();
    expect(card.querySelector('time[datetime="2090-05-06T07:08:09.000Z"]')).not.toBeNull();

    const form = await openEditForm();
    const mode = within(form).getByLabelText('Expiry');
    expect(mode).toHaveValue('keep');
    expect(mode).toHaveAccessibleDescription(/^Current expiry: /);
    expect(mode).not.toHaveAccessibleDescription(/in the past/);
    expect(optionsOf(mode)).toEqual([
      ['keep', 'Keep the current expiry'],
      ['set', 'Change the expiry'],
      ['clear', 'Remove the expiry'],
    ]);
    expect(
      form.querySelector('time[datetime="2090-05-06T07:08:09.000Z"]'),
    ).not.toBeNull();
    // "Set" starts from the current value; unchanged, there is nothing to
    // save.
    await userEvent.selectOptions(mode, 'set');
    const expiry = within(form).getByLabelText('New expiry (UTC)');
    expect(expiry).toHaveValue('2090-05-06T07:08:09Z');
    const save = within(form).getByRole('button', { name: 'Save changes' });
    expect(save).toHaveAttribute('aria-disabled', 'true');
    expect(save).toHaveAccessibleDescription('No changes to save.');

    await userEvent.clear(expiry);
    await userEvent.type(expiry, '2091-01-31T00:00:00Z');
    await userEvent.click(save);
    await screen.findByText('Changes to link promo saved.');
    expect(mockUrlPairs.patches).toEqual([
      {
        slug: 'promo',
        body: { expires_at: '2091-01-31T00:00:00Z' },
        status: 200,
      },
    ]);
    // The card shows what the server confirmed ...
    await waitFor(() => {
      expect(
        card.querySelector('time[datetime="2091-01-31T00:00:00.000Z"]'),
      ).not.toBeNull();
    });
    // ... and so does the form when it is opened again.
    const reopened = await openEditForm();
    await userEvent.selectOptions(
      within(reopened).getByLabelText('Expiry'),
      'set',
    );
    expect(within(reopened).getByLabelText('New expiry (UTC)')).toHaveValue(
      '2091-01-31T00:00:00Z',
    );
  });

  it('shows the saved expiry after a reload of the page', async () => {
    seed();
    const first = await openDetail();
    const form = await openEditForm();
    await userEvent.selectOptions(within(form).getByLabelText('Expiry'), 'set');
    await userEvent.type(
      within(form).getByLabelText('New expiry (UTC)'),
      '2092-03-04T05:06:07Z',
    );
    await userEvent.click(within(form).getByRole('button', { name: 'Save changes' }));
    await screen.findByText('Changes to link promo saved.');
    first.unmount();

    // A fresh application instance: nothing but the server's state.
    await openDetail();
    const card = screen.getByRole('region', { name: 'Link' });
    expect(
      card.querySelector('time[datetime="2092-03-04T05:06:07.000Z"]'),
    ).not.toBeNull();
    const again = await openEditForm();
    expect(
      within(again).getByLabelText('Expiry'),
    ).toHaveAccessibleDescription(/^Current expiry: (?!none)/);
  });

  it('removes an expiry with exactly {"expires_at":null}', async () => {
    seed({ expires_at: '2090-05-06T07:08:09Z' });
    await openDetail();
    const card = screen.getByRole('region', { name: 'Link' });
    const form = await openEditForm();
    await userEvent.selectOptions(within(form).getByLabelText('Expiry'), 'clear');
    expect(
      within(form).queryByLabelText('New expiry (UTC)'),
    ).not.toBeInTheDocument();
    await userEvent.click(within(form).getByRole('button', { name: 'Save changes' }));
    await screen.findByText('Changes to link promo saved.');
    expect(mockUrlPairs.patches).toEqual([
      { slug: 'promo', body: { expires_at: null }, status: 200 },
    ]);
    await waitFor(() => {
      expect(within(card).getByText('Never')).toBeInTheDocument();
    });
  });

  it('says that a past expiry has lapsed, and still refuses to set a past one', async () => {
    seed({ status: 'expired', expires_at: '2020-01-01T00:00:00Z' });
    await openDetail();
    const card = screen.getByRole('region', { name: 'Link' });
    expect(within(card).getByText('expired')).toBeInTheDocument();
    expect(card.querySelector('time[datetime="2020-01-01T00:00:00.000Z"]')).not.toBeNull();

    const form = await openEditForm();
    const mode = within(form).getByLabelText('Expiry');
    expect(mode).toHaveAccessibleDescription(
      /^Current expiry: .+ \(in the past: the link has expired\)$/,
    );
    // Keeping it is not an error: other fields can be edited.
    const save = within(form).getByRole('button', { name: 'Save changes' });
    expect(save).toHaveAccessibleDescription('No changes to save.');
    // Setting it again, still in the past, is refused before any request.
    await userEvent.selectOptions(mode, 'set');
    const expiry = within(form).getByLabelText('New expiry (UTC)');
    expect(expiry).toHaveValue('2020-01-01T00:00:00Z');
    expect(expiry).toHaveAccessibleDescription(
      /The expiry must be in the future\./,
    );
    expect(save).toHaveAttribute('aria-disabled', 'true');
    await userEvent.click(save);
    expect(mockBackend.requestsTo('PATCH', DETAIL)).toHaveLength(0);
  });

  it('reports a 429 from the mutation budget with its own wait and keeps reads working', async () => {
    seed();
    await openDetail();
    await screen.findByRole('group', { name: 'Link metrics' });
    const form = await openEditForm();
    const tags = within(form).getByLabelText('Tags');
    await userEvent.type(tags, ', extra');
    mockBackend.rateLimitMutations(1);
    await userEvent.click(within(form).getByRole('button', { name: 'Save changes' }));

    const alert = await within(form).findByRole('alert');
    expect(alert).toHaveTextContent('Saving link promo failed: Too many requests');
    expect(alert).toHaveTextContent(
      `Try again in ${String(MOCK_MUTATION_RETRY_AFTER_SECONDS)} s.`,
    );
    expect(alert).not.toHaveTextContent(
      `Try again in ${String(MOCK_RETRY_AFTER_SECONDS)} s.`,
    );
    expect(alert).toHaveTextContent(/Code: rate_limited/);
    // Nothing changed, the draft is kept, and the page's reads are fine.
    expect(mockUrlPairs.all[0]?.tags).toEqual(['spring', 'email']);
    expect(tags).toHaveValue('spring, email, extra');
    expect(screen.queryByText('Earlier data')).not.toBeInTheDocument();
    const summaries = queryOf(ANALYTICS).length;
    await userEvent.selectOptions(
      screen.getAllByLabelText('Time range')[0] as HTMLElement,
      '7d',
    );
    await waitFor(() => {
      expect(queryOf(ANALYTICS).length).toBeGreaterThan(summaries);
    });
    expect(
      within(screen.getByRole('region', { name: 'Summary' })).queryByRole('alert'),
    ).not.toBeInTheDocument();

    // The budget recovered: the same draft saves.
    await userEvent.click(within(form).getByRole('button', { name: 'Save changes' }));
    await screen.findByText('Changes to link promo saved.');
    expect(mockUrlPairs.all[0]?.tags).toEqual(['spring', 'email', 'extra']);
  });

  it('validates at the server limits and associates each error with its field', async () => {
    seed();
    await openDetail();
    const form = await openEditForm();
    const save = within(form).getByRole('button', { name: 'Save changes' });
    const tags = within(form).getByLabelText('Tags');

    await userEvent.clear(tags);
    await userEvent.type(tags, 'a'.repeat(32));
    expect(tags).not.toHaveAttribute('aria-invalid');
    expect(save).toHaveAttribute('aria-disabled', 'false');
    await userEvent.type(tags, 'a');
    expect(tags).toHaveAttribute('aria-invalid', 'true');
    expect(tags).toHaveAccessibleDescription(/A tag is at most 32 characters\./);
    expect(save).toHaveAttribute('aria-disabled', 'true');
    expect(save).toHaveAccessibleDescription(
      'Correct the marked fields to save.',
    );

    await userEvent.clear(tags);
    await userEvent.type(tags, 'has space');
    expect(tags).toHaveAccessibleDescription(/letters, digits/);
    await userEvent.clear(tags);
    await userEvent.type(tags, 'ok');

    const metadata = within(form).getByLabelText('Metadata');
    await userEvent.clear(metadata);
    await userEvent.type(metadata, 'no-separator');
    expect(metadata).toHaveAttribute('aria-invalid', 'true');
    expect(metadata).toHaveAccessibleDescription(/Line 1: write key=value\./);
    await userEvent.clear(metadata);

    const name = within(form).getByLabelText('Campaign name');
    await userEvent.clear(name);
    await userEvent.click(name);
    await userEvent.paste('n'.repeat(129));
    expect(name).toHaveAttribute('aria-invalid', 'true');
    expect(name).toHaveAccessibleDescription('At most 128 bytes.');
    await userEvent.clear(name);
    await userEvent.click(name);
    await userEvent.paste('n'.repeat(128));
    expect(name).not.toHaveAttribute('aria-invalid');

    await userEvent.selectOptions(within(form).getByLabelText('Expiry'), 'set');
    const expiry = within(form).getByLabelText('New expiry (UTC)');
    await userEvent.type(expiry, '2001-01-01T00:00:00Z');
    expect(expiry).toHaveAccessibleDescription(
      /The expiry must be in the future\./,
    );
    expect(save).toHaveAttribute('aria-disabled', 'true');
    await userEvent.click(save);
    expect(mockBackend.requestsTo('PATCH', DETAIL)).toHaveLength(0);
  });

  it('maps a server 400 to a form-level error with the request id and keeps the draft', async () => {
    seed();
    await openDetail();
    const form = await openEditForm();
    const tags = within(form).getByLabelText('Tags');
    await userEvent.type(tags, ', extra');
    server.use(
      http.patch(apiPath('/url-pairs/:slug'), () =>
        apiErrorResponse(400, 'invalid_request', 'tags: invalid'),
      ),
    );
    await userEvent.click(within(form).getByRole('button', { name: 'Save changes' }));

    const alert = await within(form).findByRole('alert');
    expect(alert).toHaveTextContent('Saving link promo failed: Invalid request');
    expect(alert).toHaveTextContent('tags: invalid');
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    expect(tags).toHaveValue('spring, email, extra');
    expect(tags).not.toHaveAttribute('aria-invalid');
    expect(
      within(screen.getByRole('region', { name: 'Link' })).queryByText('extra'),
    ).not.toBeInTheDocument();
    expect(
      within(form).getByRole('button', { name: 'Save changes' }),
    ).toHaveAttribute('aria-disabled', 'false');
  });
});

describe('link detail: deleted link', () => {
  const MUTATION_CONTROLS = /^(Edit|Disable|Enable|Save|Delete|Restore)/;

  for (const role of ['admin', 'read-only'] as const) {
    it(`renders read-only for ${role}: no edit, enable or disable control`, async () => {
      seed({ status: 'deleted' });
      await openDetail(
        '/admin/url-pairs/promo',
        role === 'admin' ? undefined : role,
      );
      const card = screen.getByRole('region', { name: 'Link' });
      expect(within(card).getByText('deleted')).toBeInTheDocument();
      // Its analytics are still served and shown.
      await screen.findByRole('group', { name: 'Link metrics' });
      await screen.findByRole('table', { name: 'Recent redirect events' });
      await screen.findByRole('table', { name: 'Referrers' });
      expect(
        screen.queryByRole('button', { name: MUTATION_CONTROLS }),
      ).not.toBeInTheDocument();
      expect(
        screen.queryByRole('form', { name: /Edit link/ }),
      ).not.toBeInTheDocument();
      expect(screen.queryByRole('alert')).not.toBeInTheDocument();
      expect(mockBackend.requestsTo('PATCH', DETAIL)).toHaveLength(0);
    });
  }

  it('reports a save refused with 409 slug_conflict as "deleted", closes the form and refetches', async () => {
    seed();
    await openDetail();
    const form = await openEditForm();
    await userEvent.type(within(form).getByLabelText('Tags'), ', extra');
    // Another operator deletes the link while the form is open.
    mockUrlPairs.replace('promo', { status: 'deleted' });
    const readsBefore = mockBackend.requestsTo('GET', DETAIL).length;
    await userEvent.click(within(form).getByRole('button', { name: 'Save changes' }));

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Saving link promo failed: Link deleted');
    expect(alert).toHaveTextContent(
      'This link was deleted; it cannot be edited here.',
    );
    expect(alert).toHaveTextContent('Code: slug_conflict');
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    // Not the generic failure, and nothing to retry.
    expect(alert).not.toHaveTextContent('Something went wrong');
    expect(alert).not.toHaveTextContent('restore it first');
    expect(
      within(alert).queryByRole('button', { name: 'Try again' }),
    ).not.toBeInTheDocument();

    expect(mockUrlPairs.patches).toEqual([
      { slug: 'promo', body: { tags: ['spring', 'email', 'extra'] }, status: 409 },
    ]);
    // The link was read again: the page shows it as it now is.
    expect(mockBackend.requestsTo('GET', DETAIL).length).toBeGreaterThan(
      readsBefore,
    );
    const card = screen.getByRole('region', { name: 'Link' });
    expect(within(card).getByText('deleted')).toBeInTheDocument();
    expect(within(card).queryByText('extra')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('form', { name: /Edit link/ }),
    ).not.toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: MUTATION_CONTROLS }),
    ).not.toBeInTheDocument();
    expect(screen.queryByText(/saved\./)).not.toBeInTheDocument();
  });

  it('does not open the form for a link deleted since the page loaded', async () => {
    seed();
    await openDetail();
    mockUrlPairs.replace('promo', { status: 'deleted' });
    await userEvent.click(screen.getByRole('button', { name: 'Edit' }));
    const card = screen.getByRole('region', { name: 'Link' });
    await waitFor(() => {
      expect(within(card).getByText('deleted')).toBeInTheDocument();
    });
    expect(
      screen.queryByRole('form', { name: /Edit link/ }),
    ).not.toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: MUTATION_CONTROLS }),
    ).not.toBeInTheDocument();
    expect(mockBackend.requestsTo('PATCH', DETAIL)).toHaveLength(0);
  });

  it('reports a disable refused with 409 slug_conflict, closes the dialog and drops the control', async () => {
    seed();
    await openDetail();
    mockUrlPairs.replace('promo', { status: 'deleted' });
    await userEvent.click(screen.getByRole('button', { name: 'Disable promo' }));
    await userEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', {
        name: 'Disable link',
      }),
    );
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Disabling link promo failed: Link deleted');
    expect(alert).toHaveTextContent(
      'This link was deleted; it cannot be edited here.',
    );
    expect(alert).toHaveTextContent('Code: slug_conflict');
    expect(
      within(alert).queryByRole('button', { name: 'Try again' }),
    ).not.toBeInTheDocument();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(
      within(screen.getByRole('region', { name: 'Link' })).getByText('deleted'),
    ).toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: MUTATION_CONTROLS }),
    ).not.toBeInTheDocument();
    expect(mockUrlPairs.patches).toEqual([
      { slug: 'promo', body: { enabled: false }, status: 409 },
    ]);
  });
});

describe('link detail: lifetime statistics', () => {
  it('shows the lifetime redirects of the link, and a change does not move them', async () => {
    seed({
      stats: {
        total_redirects: 12_345,
        redirects_24h: 5,
        redirects_7d: 50,
        last_accessed_at: '2026-01-02T03:04:05Z',
      },
    });
    await openDetail();
    const card = screen.getByRole('region', { name: 'Link' });
    const lifetime = within(card).getByTestId('lifetime-redirects');
    expect(lifetime).toHaveTextContent('12,345');
    expect(card).toHaveTextContent('Redirects (all time)');

    await userEvent.click(screen.getByRole('button', { name: 'Disable promo' }));
    await userEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', {
        name: 'Disable link',
      }),
    );
    await screen.findByText('Link promo disabled.');
    expect(within(card).getByText('disabled')).toBeInTheDocument();
    expect(within(card).getByTestId('lifetime-redirects')).toHaveTextContent(
      '12,345',
    );
    expect(mockUrlPairs.all[0]?.stats.total_redirects).toBe(12_345);
  });
});
