import { screen, within } from '@testing-library/react';
import { http, HttpResponse } from 'msw';
import { describe, expect, it } from 'vitest';

import { apiPath } from '../../test/msw/handlers';
import { mockLinkAnalytics } from '../../test/msw/linkAnalytics';
import { ADMIN_IDENTITY, mockBackend } from '../../test/msw/mockBackend';
import { server } from '../../test/msw/server';
import { makeUrlPair, mockUrlPairs } from '../../test/msw/urlPairs';
import { renderInRouter } from '../../test/renderInRouter';
import {
  REFERRERS_SITE_HINT,
  REFERRERS_TRUNCATED_NOTE,
  ReferrerTable,
} from './ReferrerTable';

const REFERRERS = '/admin/api/v1/analytics/links/promo/referrers';
const XSS = '<img src=x onerror=alert(1)>';

function Table() {
  return <ReferrerTable slug="promo" />;
}

async function mount(): Promise<HTMLElement> {
  mockUrlPairs.seed([makeUrlPair(1, { slug: 'promo' })]);
  await renderInRouter(Table, { as: ADMIN_IDENTITY });
  return screen.findByRole('region', { name: 'Referrers' });
}

function rows(table: HTMLElement): string[] {
  return Array.from(table.querySelectorAll('tbody tr'), (row) =>
    Array.from(row.querySelectorAll('td'), (cell) => cell.textContent)
      .slice(0, 2)
      .join(' | '),
  );
}

describe('ReferrerTable', () => {
  it('lists the referring sites as served and calls an empty one "Direct / none"', async () => {
    mockLinkAnalytics.seedReferrers([
      { referrer: '', count: 1200 },
      { referrer: 'https://news.example/story', count: 7 },
      { referrer: 'https://social.example/post', count: 7 },
    ]);
    const region = await mount();
    const table = await within(region).findByRole('table', {
      name: 'Referrers',
    });
    expect(rows(table)).toEqual([
      'Direct / none | 1,200',
      'https://news.example | 7',
      'https://social.example | 7',
    ]);
    // The header names the site, and a hint says the page is not kept.
    expect(screen.getByText(REFERRERS_SITE_HINT)).toBeVisible();
    expect(REFERRERS_SITE_HINT).toMatch(/never the page address/);
    // The counts follow the date range, and the header says so.
    expect(
      within(table)
        .getAllByRole('columnheader')
        .map((header) => header.textContent),
    ).toEqual(['Referring site', 'Redirects (in range)', 'Actions']);
    const query = mockBackend.requestsTo('GET', REFERRERS)[0]?.path ?? '';
    expect(
      [...new URLSearchParams(query.split('?')[1] ?? '').keys()].sort(),
    ).toEqual(['from', 'page', 'page_size', 'to']);
    expect(screen.queryByRole('note')).not.toBeInTheDocument();
  });

  it('shows referrers that differ by path, query or credentials as ONE origin row, reducing nothing itself', async () => {
    // What the traffic carried; the (mock) server reduces and groups it.
    mockLinkAnalytics.seedReferrers([
      { referrer: 'https://site.example/a', count: 1 },
      { referrer: 'https://site.example/b?x=1', count: 1 },
      { referrer: 'https://user:pw@cred.example/p?token=abc#frag', count: 1 },
      { referrer: 'HTTPS://Loud.Example:8443/Path', count: 4 },
      { referrer: 'android-app://com.example.app', count: 1 },
      { referrer: 'about:blank', count: 1 },
      { referrer: 'news.example/no-scheme', count: 1 },
      { referrer: '', count: 2 },
    ]);
    const region = await mount();
    const table = await within(region).findByRole('table', {
      name: 'Referrers',
    });
    expect(rows(table)).toEqual([
      'Direct / none | 5',
      'https://loud.example:8443 | 4',
      'https://site.example | 2',
      'https://cred.example | 1',
    ]);
    for (const dropped of ['pw', 'token', 'frag', '/p', 'android-app']) {
      expect(table.textContent).not.toContain(dropped);
    }
  });

  it('renders a value exactly as served: no client-side reduction', async () => {
    // Not something the server sends; proves the console does not rewrite.
    mockLinkAnalytics.seedReferrersVerbatim([
      { referrer: 'https://site.example/a', count: 1 },
      { referrer: 'https://site.example/b', count: 1 },
    ]);
    const region = await mount();
    const table = await within(region).findByRole('table', {
      name: 'Referrers',
    });
    expect(rows(table)).toEqual([
      'https://site.example/a | 1',
      'https://site.example/b | 1',
    ]);
  });

  it('renders a hostile referrer as text and never as a link', async () => {
    mockLinkAnalytics.seedReferrersVerbatim([
      { referrer: XSS, count: 2 },
      { referrer: 'javascript:alert(1)', count: 1 },
    ]);
    const region = await mount();
    const table = await within(region).findByRole('table');
    expect(within(table).getByText(XSS)).toBeVisible();
    expect(within(table).getByText('javascript:alert(1)')).toBeVisible();
    expect(within(table).queryByRole('link')).not.toBeInTheDocument();
    expect(document.querySelector('img')).toBeNull();
    expect(document.querySelector('script')).toBeNull();
  });

  it('says that the list is based on a capped sample when the answer is truncated', async () => {
    mockLinkAnalytics.setReferrersTruncated(true);
    const region = await mount();
    await within(region).findByRole('table');
    const note = screen.getByRole('note');
    expect(note).toHaveTextContent(REFERRERS_TRUNCATED_NOTE);
    expect(note).toHaveTextContent('most recent 50,000 redirect events');
    expect(note).toHaveTextContent('1,000 distinct referrers');
  });

  it('says when the range holds no referrer at all', async () => {
    mockLinkAnalytics.seedReferrers([]);
    const region = await mount();
    expect(
      await within(region).findByText('No referrers in this range'),
    ).toBeInTheDocument();
  });

  it('refuses a body without the truncated flag', async () => {
    mockUrlPairs.seed([makeUrlPair(1, { slug: 'promo' })]);
    server.use(
      http.get(apiPath('/analytics/links/:slug/referrers'), () =>
        HttpResponse.json({ items: [], total: 0, page: 1, page_size: 25 }),
      ),
    );
    await renderInRouter(Table, { as: ADMIN_IDENTITY });
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
  });
});
