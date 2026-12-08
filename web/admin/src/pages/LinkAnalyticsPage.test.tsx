import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import { apiPath } from '../test/msw/handlers';
import { mockLinkAnalytics } from '../test/msw/linkAnalytics';
import { mockBackend } from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { makeUrlPair, mockUrlPairs } from '../test/msw/urlPairs';
import { renderApp } from '../test/renderApp';

const LIST = '/admin/api/v1/analytics/links';
const XSS = '<img src=x onerror=alert(1)>';

vi.setConfig({ testTimeout: 20_000 });

function seed(): void {
  mockUrlPairs.seed([
    makeUrlPair(1, { slug: 'promo', url: XSS }),
    makeUrlPair(2, { slug: 'docs' }),
    makeUrlPair(3, { slug: 'old-link', status: 'disabled' }),
  ]);
}

function lastQuery(): Record<string, string> {
  const all = mockBackend.requestsTo('GET', LIST);
  const last = all[all.length - 1];
  return Object.fromEntries(
    new URLSearchParams(last?.path.split('?')[1] ?? ''),
  );
}

async function openPage(path = '/admin/analytics/links', as?: 'read-only') {
  seed();
  const view = renderApp(path, as === undefined ? {} : { as });
  const table = await screen.findByRole('table', { name: 'Link analytics' });
  return { ...view, table };
}

describe('link analytics list', () => {
  it('requests the declared parameters and renders the documented columns', async () => {
    const { table } = await openPage();
    expect(
      screen.getByRole('heading', { level: 1, name: 'Link Analytics' }),
    ).toBeInTheDocument();

    const query = lastQuery();
    expect(Object.keys(query).sort()).toEqual([
      'from',
      'page',
      'page_size',
      'sort_by',
      'sort_direction',
      'to',
    ]);
    expect(query).toMatchObject({
      page: '1',
      page_size: '50',
      sort_by: 'created_at',
      sort_direction: 'desc',
    });
    expect(Number(query.to) - Number(query.from)).toBe(86_400);

    expect(
      within(table)
        .getAllByRole('columnheader')
        .map((header) => header.textContent),
    ).toEqual([
      'Short code↕',
      'Target URL',
      'Created▼',
      'Redirects (all time)',
      'Unique visitors (in range)',
      'Unique IPs (in range)',
      'Unique fingerprints (in range)',
      'Last redirect (all time)',
      'Suspicious % (in range)',
      'Status',
      'Actions',
    ]);
    // What the date range does and does not change is said in words.
    expect(
      screen.getByText(/The date range applies to the “in range” columns only/),
    ).toHaveTextContent(
      /“All time” columns count every redirect since the link was created and do not change with the range/,
    );
    // Active links only by default, newest first.
    expect(
      Array.from(table.querySelectorAll('tbody tr > td:first-child'), (cell) =>
        cell.textContent,
      ),
    ).toEqual(['docs', 'promo']);
  });

  it('shows tracking-fed columns as "Not collected yet" and real numbers once collected', async () => {
    const { table } = await openPage();
    const row = within(table).getAllByRole('row')[1] as HTMLElement;
    expect(within(row).getAllByText('Not collected yet')).toHaveLength(4);
    expect(within(row).getByText('20')).toBeInTheDocument();
  });

  it('takes "collected" from the flag beside the items, never from the numbers or from a row', async () => {
    // Non-zero numbers and a stray per-row flag: the envelope says no.
    mockLinkAnalytics.overrideSummary({ unique_visitors: 9, suspicious_pct: 40 });
    server.use(
      http.get(apiPath('/analytics/links'), () =>
        HttpResponse.json({
          items: [
            {
              slug: 'promo',
              url: 'https://example.com/',
              created_at: '2026-01-01T00:00:00Z',
              redirects: 7,
              unique_visitors: 9,
              unique_ips: 9,
              unique_fingerprints: 9,
              last_redirect: null,
              suspicious_pct: 40,
              status: 'active',
              tracking: { available: true },
            },
          ],
          total: 1,
          page: 1,
          page_size: 50,
          tracking: { available: false },
        }),
      ),
    );
    const { table } = await openPage();
    const row = within(table).getAllByRole('row')[1] as HTMLElement;
    expect(within(row).getAllByText('Not collected yet')).toHaveLength(4);
    expect(within(row).queryByText('9')).not.toBeInTheDocument();
    expect(within(row).queryByText('40%')).not.toBeInTheDocument();
    // Lifetime figures are real either way.
    expect(within(row).getByText('7')).toBeInTheDocument();
    expect(within(row).getByText('Never')).toBeInTheDocument();
  });

  it('refuses a list without the tracking flag instead of guessing', async () => {
    seed();
    server.use(
      http.get(apiPath('/analytics/links'), () =>
        HttpResponse.json({ items: [], total: 0, page: 1, page_size: 50 }),
      ),
    );
    renderApp('/admin/analytics/links');
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(screen.queryByText('No links yet')).not.toBeInTheDocument();
  });

  it('shows measured values, zeros included, when tracking is available', async () => {
    mockLinkAnalytics.setTracking(true);
    mockLinkAnalytics.overrideSummary({ unique_visitors: 3, suspicious_pct: 2.5 });
    const { table } = await openPage();
    const row = within(table).getAllByRole('row')[1] as HTMLElement;
    expect(within(row).queryByText('Not collected yet')).not.toBeInTheDocument();
    expect(within(row).getByText('3')).toBeInTheDocument();
    expect(within(row).getByText('2.5%')).toBeInTheDocument();
    expect(within(row).getAllByText('0')).toHaveLength(2);
  });

  it('renders the target as text and links only the short code, to the detail page', async () => {
    const { table, router } = await openPage();
    expect(within(table).getByText(XSS)).toBeInTheDocument();
    expect(document.querySelector('img')).toBeNull();
    const links = within(table).getAllByRole('link');
    expect(links.map((link) => link.getAttribute('href'))).toEqual([
      '/admin/analytics/links/docs',
      '/admin/analytics/links/promo',
    ]);

    await userEvent.click(within(table).getByRole('link', { name: 'promo' }));
    expect(
      await screen.findByRole('heading', { level: 1, name: 'Link promo' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe(
      '/admin/analytics/links/promo',
    );
  });

  it('sorts and filters on the server through URL state', async () => {
    const { table, router } = await openPage(
      '/admin/analytics/links?status=disabled&range=7d',
    );
    expect(lastQuery()).toMatchObject({ status: 'disabled' });
    expect(Number(lastQuery().to) - Number(lastQuery().from)).toBe(7 * 86_400);
    expect(within(table).getByText('old-link')).toBeInTheDocument();

    await userEvent.click(
      within(table).getByRole('button', { name: /Short code/ }),
    );
    await waitFor(() => {
      expect(lastQuery()).toMatchObject({
        sort_by: 'slug',
        sort_direction: 'desc',
        status: 'disabled',
      });
    });
    expect(
      new URLSearchParams(router.history.location.search).get('sort_by'),
    ).toBe('slug');
  });

  it('is fully usable read-only and offers no mutation control', async () => {
    const { table } = await openPage('/admin/analytics/links', 'read-only');
    expect(within(table).getByText('docs')).toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: /^(Disable|Enable|Edit)/ }),
    ).not.toBeInTheDocument();
  });

  function statusValues(): string[] {
    return within(screen.getByRole('combobox', { name: 'Status' }))
      .getAllByRole('option')
      .map((option) => (option as HTMLOptionElement).value);
  }

  it('offers the all / deleted status values only with url_pairs:write', async () => {
    const admin = await openPage();
    expect(statusValues()).toEqual(['', 'all', 'disabled', 'expired', 'deleted']);
    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'Status' }),
      'all',
    );
    await waitFor(() => {
      expect(lastQuery()).toMatchObject({ status: 'all' });
    });
    expect(await within(admin.table).findByText('old-link')).toBeInTheDocument();
  });

  it('offers a read-only user the read-allowed status values', async () => {
    await openPage('/admin/analytics/links', 'read-only');
    expect(statusValues()).toEqual(['', 'disabled', 'expired']);
  });

  for (const status of ['deleted', 'all']) {
    it(`falls back to the default when a read-only user opens ?status=${status}`, async () => {
      mockUrlPairs.seed([
        makeUrlPair(1, { slug: 'promo' }),
        makeUrlPair(2, { slug: 'gone', status: 'deleted' }),
      ]);
      const { router } = renderApp(
        `/admin/analytics/links?status=${status}&range=7d`,
        { as: 'read-only' },
      );
      const table = await screen.findByRole('table', {
        name: 'Link analytics',
      });
      // The default view, not the 403 the server has for this request.
      expect(screen.queryByRole('alert')).not.toBeInTheDocument();
      expect(within(table).getByText('promo')).toBeInTheDocument();
      expect(within(table).queryByText('gone')).not.toBeInTheDocument();
      expect(screen.getByRole('combobox', { name: 'Status' })).toHaveValue('');
      const sent = mockBackend
        .requestsTo('GET', LIST)
        .map((entry) => new URLSearchParams(entry.path.split('?')[1] ?? ''));
      expect(sent.length).toBeGreaterThan(0);
      for (const params of sent) {
        expect(params.has('status')).toBe(false);
        // The rest of the URL state is honoured.
        expect(Number(params.get('to')) - Number(params.get('from'))).toBe(
          7 * 86_400,
        );
      }
      await waitFor(() => {
        const search = new URLSearchParams(router.history.location.search);
        expect(search.has('status')).toBe(false);
        expect(search.get('range')).toBe('7d');
      });
    });
  }

  it('shows deleted links to an admin who asks for them', async () => {
    mockUrlPairs.seed([
      makeUrlPair(1, { slug: 'promo' }),
      makeUrlPair(2, { slug: 'gone', status: 'deleted' }),
    ]);
    renderApp('/admin/analytics/links?status=deleted');
    const table = await screen.findByRole('table', { name: 'Link analytics' });
    expect(lastQuery()).toMatchObject({ status: 'deleted' });
    expect(within(table).getByText('gone')).toBeInTheDocument();
    expect(within(table).queryByText('promo')).not.toBeInTheDocument();
  });
});
