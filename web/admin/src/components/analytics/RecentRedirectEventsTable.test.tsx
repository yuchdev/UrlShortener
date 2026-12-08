import { screen, within } from '@testing-library/react';
import { http, HttpResponse } from 'msw';
import { describe, expect, it } from 'vitest';

import { apiPath } from '../../test/msw/handlers';
import { mockLinkAnalytics } from '../../test/msw/linkAnalytics';
import { ADMIN_IDENTITY, mockBackend } from '../../test/msw/mockBackend';
import { server } from '../../test/msw/server';
import { makeUrlPair, mockUrlPairs } from '../../test/msw/urlPairs';
import { renderInRouter } from '../../test/renderInRouter';
import { RecentRedirectEventsTable } from './RecentRedirectEventsTable';

const EVENTS = '/admin/api/v1/analytics/links/promo/events';
const XSS = '<img src=x onerror=alert(1)>';
const HOSTILE_DOMAIN = '<script>alert(3)</script>';
/** As a browser-less client can send it: quotes around a tag. */
const HOSTILE_AGENT = `"><img src=x onerror=alert(1)>'"`;

function Table() {
  return <RecentRedirectEventsTable slug="promo" />;
}

async function mount(): Promise<HTMLElement> {
  mockUrlPairs.seed([makeUrlPair(1, { slug: 'promo' })]);
  await renderInRouter(Table, { as: ADMIN_IDENTITY });
  return screen.findByRole('region', { name: 'Recent redirect events' });
}

function lastQuery(): Record<string, string> {
  const all = mockBackend.requestsTo('GET', EVENTS);
  const last = all[all.length - 1];
  return Object.fromEntries(
    new URLSearchParams(last?.path.split('?')[1] ?? ''),
  );
}

describe('RecentRedirectEventsTable', () => {
  it('says so when the range holds no events', async () => {
    mockLinkAnalytics.seedEvents([]);
    const region = await mount();
    expect(
      await within(region).findByText('No redirect events in this range'),
    ).toBeInTheDocument();
    expect(
      within(region).getByText('Events are listed newest first.'),
    ).toBeInTheDocument();
    expect(within(region).queryByRole('table')).not.toBeInTheDocument();
    // The request is bound to the global range and pages on the server.
    expect(Object.keys(lastQuery()).sort()).toEqual([
      'from',
      'page',
      'page_size',
      'to',
    ]);
  });

  it('lists the events of the API in its order, with epoch-second times', async () => {
    const now = Math.floor(Date.now() / 1000);
    mockLinkAnalytics.seedEvents([
      {
        event_id: 'SdYdyUFawDYChj0DkpbM',
        occurred_at: now - 60,
        status_code: 302,
        domain: '127.0.0.1',
        referrer: 'https://social.example/post',
        user_agent: 'AgentTwo/2.0',
      },
      {
        event_id: 'QIB4MEmX0nR2N4NAqaRS',
        occurred_at: now - 120,
        status_code: 410,
        domain: '127.0.0.1',
        referrer: '',
        user_agent: 'AgentOne/1.0',
      },
    ]);
    const region = await mount();
    const table = await within(region).findByRole('table', {
      name: 'Recent redirect events',
    });
    expect(
      within(table)
        .getAllByRole('columnheader')
        .map((header) => header.textContent),
    ).toEqual(['Time', 'Status', 'Domain', 'Referring site', 'User agent']);
    const rows = Array.from(table.querySelectorAll('tbody tr'), (row) =>
      Array.from(row.querySelectorAll('td'), (cell) => cell.textContent).slice(
        1,
      ),
    );
    expect(rows).toEqual([
      ['302', '127.0.0.1', 'https://social.example', 'AgentTwo/2.0'],
      // An empty referrer is a dash, not an empty cell.
      ['410', '127.0.0.1', '—', 'AgentOne/1.0'],
    ]);
    // Epoch seconds are rendered as a time, not as a number.
    const times = Array.from(table.querySelectorAll('tbody time'), (time) =>
      time.getAttribute('datetime'),
    );
    expect(times).toEqual([
      new Date((now - 60) * 1000).toISOString(),
      new Date((now - 120) * 1000).toISOString(),
    ]);
    expect(within(region).getAllByText('Showing 1–2 of 2')).not.toHaveLength(0);
  });

  it.each([XSS, HOSTILE_AGENT])(
    'renders the user agent %s as visible text, creating no element',
    async (agent) => {
      mockLinkAnalytics.seedEventsVerbatim([
        {
          event_id: 'evt_x',
          occurred_at: Math.floor(Date.now() / 1000) - 30,
          status_code: 302,
          domain: HOSTILE_DOMAIN,
          referrer: 'javascript:alert(2)',
          user_agent: agent,
        },
      ]);
      const region = await mount();
      const table = await within(region).findByRole('table');
      // The markup is on screen as characters ...
      expect(within(table).getByText(agent)).toBeVisible();
      expect(within(table).getByText(HOSTILE_DOMAIN)).toBeVisible();
      expect(within(table).getByText('javascript:alert(2)')).toBeVisible();
      // ... and nothing was parsed from it: no image, no script, no link.
      expect(document.querySelector('img')).toBeNull();
      expect(document.querySelector('script')).toBeNull();
      expect(within(table).queryByRole('link')).not.toBeInTheDocument();
      expect(table.querySelector('[onerror]')).toBeNull();
    },
  );

  it('has no visitor identifier column and refuses a body that carries one', async () => {
    mockUrlPairs.seed([makeUrlPair(1, { slug: 'promo' })]);
    server.use(
      http.get(apiPath('/analytics/links/:slug/events'), () =>
        HttpResponse.json({
          items: [
            {
              event_id: 'evt_1',
              occurred_at: 1_796_203_012,
              status_code: 302,
              domain: 'sho.rt',
              referrer: '',
              user_agent: 'TestAgent/1',
              client_id_hash: 'a'.repeat(64),
            },
          ],
          total: 1,
          page: 1,
          page_size: 25,
        }),
      ),
    );
    await renderInRouter(Table, { as: ADMIN_IDENTITY });
    const region = await screen.findByRole('region', {
      name: 'Recent redirect events',
    });
    // Development and test builds fail loudly on the extra key (T-159).
    expect(
      await within(region).findByText('Unexpected response'),
    ).toBeInTheDocument();
    expect(region.textContent).not.toContain('a'.repeat(64));
  });
});
