import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import {
  apiRequests,
  bodyRows,
  identityRequests,
  queryOf,
  sectionToggle,
  sortableHeaders,
} from '../test/identityPages';
import { apiPath } from '../test/msw/handlers';
import {
  makeVisitorProfiles,
  MOCK_IDENTITY_RETRY_AFTER_SECONDS,
  mockIdentity,
  mockIdentityId,
} from '../test/msw/identity';
import { mockBackend } from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp } from '../test/renderApp';

vi.setConfig({ testTimeout: 20_000 });

const LIST = '/visitor-profiles';
const DEFAULT_QUERY = {
  page: '1',
  page_size: '50',
  sort_by: 'last_seen_at',
  sort_direction: 'desc',
};
const V1 = mockIdentityId('visitor', 1);
const F1 = mockIdentityId('fingerprint', 1);
const DETAIL = `${LIST}/${V1}`;
const XSS = '<img src=x onerror=alert(1)>';
const RETRY = `This session sent too many requests. Try again in ${String(MOCK_IDENTITY_RETRY_AFTER_SECONDS)} s.`;

async function openList(path = '/admin/visitor-profiles') {
  const view = renderApp(path);
  await screen.findByRole('table', { name: 'Visitor profiles' });
  return view;
}

async function openDetail(path = `/admin/visitor-profiles/${V1}`) {
  const view = renderApp(path);
  await screen.findByRole('group', { name: 'Visitor profile metrics' });
  return view;
}

function lastListQuery(): Record<string, string> {
  return queryOf(identityRequests().at(-1));
}

describe('Visitor profiles: list', () => {
  it('says that nothing may have been collected yet when the list is empty', async () => {
    renderApp('/admin/visitor-profiles');
    expect(
      await screen.findByText('No visitor profiles to show'),
    ).toBeInTheDocument();
    // Names both possibilities, claims neither.
    expect(
      screen.getByText(
        /No identity data has been collected yet, or none is retained any more\./,
      ),
    ).toBeInTheDocument();
    expect(screen.queryByText('Nothing to show')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Visitor profiles' }),
    ).not.toBeInTheDocument();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(apiRequests()).toHaveLength(1);
    expect(lastListQuery()).toEqual(DEFAULT_QUERY);
  });

  it('requests exactly the declared parameters and lists profiles by shortened surrogate id', async () => {
    mockIdentity.seed({ visitors: makeVisitorProfiles(3) });
    await openList();

    expect(apiRequests()).toEqual([
      `${LIST}?page=1&page_size=50&sort_by=last_seen_at&sort_direction=desc`,
    ]);
    const rows = bodyRows('Visitor profiles');
    expect(rows).toHaveLength(3);
    const first = rows[0];
    if (first === undefined) {
      throw new Error('no row');
    }
    const link = within(first).getByRole('link', {
      name: `Visitor profile ${V1.slice(0, 8)}…`,
    });
    expect(link).toHaveAttribute('href', `/admin/visitor-profiles/${V1}`);
    expect(
      within(first).getByRole('link', {
        name: `Fingerprint ${F1.slice(0, 8)}…`,
      }),
    ).toHaveAttribute('href', `/admin/fingerprints/${F1}`);
    // Shortened on screen: no full id in the table text.
    expect(first.textContent).not.toContain(V1);
    expect(first.textContent).not.toContain(F1);
    expect(first).toHaveTextContent('999');
    expect(first).toHaveTextContent('Medium risk');
  });

  it('copies the full id of a profile from its row', async () => {
    mockIdentity.seed({ visitors: makeVisitorProfiles(1) });
    const user = userEvent.setup();
    await openList();
    await user.click(
      screen.getByRole('button', {
        name: `Copy full ID of visitor profile ${V1.slice(0, 8)}…`,
      }),
    );
    expect(await screen.findByText('Copied')).toBeInTheDocument();
    await expect(navigator.clipboard.readText()).resolves.toBe(V1);
  });

  it('does not prefetch: rendering and hovering the links sends nothing', async () => {
    mockIdentity.seed({ visitors: makeVisitorProfiles(3) });
    const user = userEvent.setup();
    await openList();
    const table = screen.getByRole('table', { name: 'Visitor profiles' });
    for (const link of within(table).getAllByRole('link')) {
      await user.hover(link);
      link.focus();
    }
    await user.hover(screen.getByRole('link', { name: 'Fingerprints' }));
    expect(apiRequests()).toEqual([
      `${LIST}?page=1&page_size=50&sort_by=last_seen_at&sort_direction=desc`,
    ]);
  });

  it('pages on the server, with the page in the URL', async () => {
    mockIdentity.seed({ visitors: makeVisitorProfiles(60) });
    const { router } = await openList();
    expect(bodyRows('Visitor profiles')).toHaveLength(50);
    expect(screen.getByText('Showing 1–50 of 60')).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Next' }));
    await screen.findByText('Showing 51–60 of 60');
    expect(lastListQuery()).toEqual({ ...DEFAULT_QUERY, page: '2' });
    expect(router.history.location.search).toBe('?page=2');
    expect(bodyRows('Visitor profiles')).toHaveLength(10);
  });

  it('sorts on the server, by the allowlisted fields only', async () => {
    mockIdentity.seed({ visitors: makeVisitorProfiles(5) });
    await openList();
    expect(sortableHeaders('Visitor profiles')).toEqual([
      'First seen',
      'Last seen',
      'Redirects',
      'Risk score',
    ]);

    const table = screen.getByRole('table', { name: 'Visitor profiles' });
    await userEvent.click(
      within(table).getByRole('button', { name: /Redirects/ }),
    );
    await waitFor(() => {
      expect(lastListQuery()).toEqual({
        ...DEFAULT_QUERY,
        sort_by: 'redirect_count',
      });
    });
    await userEvent.click(
      within(screen.getByRole('table', { name: 'Visitor profiles' })).getByRole(
        'button',
        { name: /Redirects/ },
      ),
    );
    await waitFor(() => {
      expect(lastListQuery()).toEqual({
        ...DEFAULT_QUERY,
        sort_by: 'redirect_count',
        sort_direction: 'asc',
      });
    });
  });

  it('never sends a sort field, a filter or a search the route does not declare', async () => {
    mockIdentity.seed({ visitors: makeVisitorProfiles(5) });
    await openList(
      '/admin/visitor-profiles?sort_by=id&sort_direction=up&q=alice&provider=noop' +
        '&risk_level=severe&visitor_profile_id=x&from=1&to=2&bucket=day',
    );
    expect(identityRequests()).toHaveLength(1);
    expect(lastListQuery()).toEqual(DEFAULT_QUERY);
  });

  it('filters by risk level only, from a fixed list, returning to page 1', async () => {
    mockIdentity.seed({ visitors: makeVisitorProfiles(60) });
    const { router } = await openList('/admin/visitor-profiles?page=2');
    const bar = within(
      screen.getByRole('search', { name: 'Visitor profiles filters' }),
    );
    // One control: no free-text search over identity data.
    expect(bar.getAllByRole('combobox')).toHaveLength(1);
    expect(bar.queryByRole('textbox')).not.toBeInTheDocument();
    expect(bar.queryByRole('searchbox')).not.toBeInTheDocument();
    expect(
      within(bar.getByRole('combobox', { name: 'Risk level' }))
        .getAllByRole('option')
        .map((option) => option.getAttribute('value')),
    ).toEqual(['', 'low', 'medium', 'high', 'critical']);

    await userEvent.selectOptions(
      bar.getByRole('combobox', { name: 'Risk level' }),
      'high',
    );
    await waitFor(() => {
      expect(lastListQuery()).toEqual({ ...DEFAULT_QUERY, risk_level: 'high' });
    });
    expect(router.history.location.search).toBe('?risk_level=high');
    await waitFor(() => {
      expect(bodyRows('Visitor profiles')).toHaveLength(15);
    });
    for (const row of bodyRows('Visitor profiles')) {
      expect(row).toHaveTextContent('High risk');
    }
  });

  it('words the empty state for a filtered list without claiming a cause', async () => {
    mockIdentity.seed({
      visitors: makeVisitorProfiles(2).map((row) => ({
        ...row,
        current_risk_level: 'low',
      })),
    });
    const { router } = renderApp('/admin/visitor-profiles?risk_level=critical');
    expect(
      await screen.findByText('No matching visitor profiles'),
    ).toBeInTheDocument();
    expect(
      screen.getByText(
        /Nothing matches the selected filters - or no identity data has been collected yet\./,
      ),
    ).toBeInTheDocument();
    await userEvent.click(
      screen.getAllByRole('button', { name: 'Clear filters' })[0] as HTMLElement,
    );
    await screen.findByRole('table', { name: 'Visitor profiles' });
    expect(router.history.location.search).toBe('');
  });

  it('keeps the rows and says when to retry after a 429', async () => {
    mockIdentity.seed({ visitors: makeVisitorProfiles(3) });
    await openList();
    mockIdentity.rateLimit(1);
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));

    expect(await screen.findByText(RETRY)).toBeInTheDocument();
    expect(bodyRows('Visitor profiles')).toHaveLength(3);
    // Not retried behind the operator's back.
    expect(identityRequests()).toHaveLength(2);

    await userEvent.click(screen.getByRole('button', { name: 'Try again' }));
    await waitFor(() => {
      expect(screen.queryByText(RETRY)).not.toBeInTheDocument();
    });
    expect(identityRequests()).toHaveLength(3);
  });

  it('renders server strings as text and never links a malformed id', async () => {
    server.use(
      http.get(apiPath(LIST), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          items: [
            {
              ...makeVisitorProfiles(1)[0],
              current_risk_level: XSS,
            },
          ],
          total: 1,
          page: 1,
          page_size: 50,
        });
      }),
    );
    await openList();
    const table = screen.getByRole('table', { name: 'Visitor profiles' });
    expect(table.querySelector('img')).toBeNull();
    expect(table).toHaveTextContent(XSS);
  });

  it.each([
    ['a stored digest under its old name', { visitor_id_hash: 'ab'.repeat(32) }],
    ['any other *_hash key', { fingerprint_hash: 'x' }],
    ['a digest-shaped value', { current_risk_level: 'cd'.repeat(32) }],
    ['a digest as the id', { id: 'ab'.repeat(32) }],
    ['a null placeholder', { primary_fingerprint_id: null }],
  ])('refuses a row that carries %s', async (_name, extra) => {
    server.use(
      http.get(apiPath(LIST), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          items: [{ ...makeVisitorProfiles(1)[0], ...extra }],
          total: 1,
          page: 1,
          page_size: 50,
        });
      }),
    );
    renderApp('/admin/visitor-profiles');
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Visitor profiles' }),
    ).not.toBeInTheDocument();
    expect(document.body.textContent).not.toMatch(/(ab|cd){32}/);
  });
});

describe('Visitor profile: addressing', () => {
  it.each([
    ['too short', 'abc123'],
    ['a digest', 'ab'.repeat(32)],
    ['upper case', V1.toUpperCase()],
    ['not hex', 'z'.repeat(32)],
    ['an encoded separator', `${'a'.repeat(28)}%2Fabc`],
    ['a dot segment', '..%2Fconsole-users'],
    ['a query-like suffix', `${V1}%3Fx=1`],
  ])('shows the invalid-address state for %s and requests nothing', async (_name, id) => {
    renderApp(`/admin/visitor-profiles/${id}`);
    expect(
      await screen.findByRole('heading', {
        level: 1,
        name: 'Invalid visitor profile address',
      }),
    ).toBeInTheDocument();
    expect(
      screen.getByText('This is not a valid visitor profile address'),
    ).toBeInTheDocument();
    // Not echoed, not sent.
    expect(screen.getByRole('main').textContent).not.toContain(
      decodeURIComponent(id).slice(0, 6),
    );
    expect(apiRequests()).toEqual([]);
  });

  it('shows the not-found state for a well-formed unknown id, after one request', async () => {
    mockIdentity.seedSample();
    const unknown = mockIdentityId('visitor', 999);
    renderApp(`/admin/visitor-profiles/${unknown}?open=events`);
    expect(
      await screen.findByText('Visitor profile not found'),
    ).toBeInTheDocument();
    expect(apiRequests()).toEqual([`${LIST}/${unknown}`]);
  });

  it('says when to retry when the record itself is rate limited', async () => {
    mockIdentity.seedSample();
    mockIdentity.rateLimit(1);
    renderApp(`/admin/visitor-profiles/${V1}`);
    expect(await screen.findByText(RETRY)).toBeInTheDocument();
    expect(apiRequests()).toEqual([DETAIL]);
    await userEvent.click(screen.getByRole('button', { name: 'Try again' }));
    await screen.findByRole('group', { name: 'Visitor profile metrics' });
    expect(apiRequests()).toEqual([DETAIL, DETAIL]);
  });
});

describe('Visitor profile: detail', () => {
  it('requests the record alone and shows its stored values', async () => {
    mockIdentity.seedSample();
    const user = userEvent.setup();
    await openDetail();

    expect(apiRequests()).toEqual([DETAIL]);
    expect(
      screen.getByRole('heading', {
        level: 1,
        name: `Visitor profile ${V1.slice(0, 8)}…`,
      }),
    ).toBeInTheDocument();
    const metrics = screen.getByRole('group', {
      name: 'Visitor profile metrics',
    });
    expect(
      within(
        within(metrics).getByRole('group', { name: 'Redirects' }),
      ).getByTestId('metric-value'),
    ).toHaveTextContent('999');
    const risk = screen.getByRole('group', { name: 'Risk' });
    expect(risk).toHaveTextContent('Medium risk');
    // The level first, the score after it.
    expect(risk.textContent).toBe('Medium riskScore 32');
    expect(
      screen.getByRole('link', { name: `Fingerprint ${F1.slice(0, 8)}…` }),
    ).toHaveAttribute('href', `/admin/fingerprints/${F1}`);

    // Every related section is closed, with the totals the record states.
    for (const [title, total] of [
      ['Fingerprints', '1 in total'],
      ['IP networks', '2 in total'],
      ['Events', '30 in total'],
    ] as const) {
      const toggle = sectionToggle(title);
      expect(toggle).toHaveAttribute('aria-expanded', 'false');
      expect(
        (toggle.closest('[data-section]') as HTMLElement).textContent,
      ).toContain(total);
    }
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(
      screen.getByText(/Nothing loaded yet: open a section below/),
    ).toBeInTheDocument();

    // No prefetch, no hover-triggered read.
    for (const link of within(screen.getByRole('main')).getAllByRole('link')) {
      await user.hover(link);
    }
    for (const title of ['Fingerprints', 'IP networks', 'Events']) {
      await user.hover(sectionToggle(title));
      sectionToggle(title).focus();
    }
    expect(apiRequests()).toEqual([DETAIL]);

    await user.click(
      screen.getByRole('button', {
        name: 'Copy full ID of this visitor profile',
      }),
    );
    await expect(navigator.clipboard.readText()).resolves.toBe(V1);
  });

  it('loads a related list only when its section is opened, with its own URL state', async () => {
    mockIdentity.seedSample();
    const { router } = await openDetail();

    await userEvent.click(sectionToggle('Events'));
    const table = await screen.findByRole('table', { name: 'Events' });
    expect(apiRequests()).toEqual([
      DETAIL,
      `${DETAIL}/events?page=1&page_size=25`,
    ]);
    expect(router.history.location.search).toBe('?open=events');
    expect(sectionToggle('Events')).toHaveAttribute('aria-expanded', 'true');

    const rows = bodyRows('Events');
    expect(rows).toHaveLength(25);
    const first = rows[0] as HTMLElement;
    // The link's detail page, by slug; the referrer as text, never a link.
    expect(within(first).getByRole('link', { name: 'Link promo' })).toHaveAttribute(
      'href',
      '/admin/url-pairs/promo',
    );
    expect(first.querySelector('time')).not.toBeNull();
    const second = rows[1] as HTMLElement;
    expect(second).toHaveTextContent('https://news.example');
    expect(within(second).getAllByRole('link')).toHaveLength(1);
    expect(table.querySelector('a[href^="http"]')).toBeNull();

    // The timeline shows the rows of the open section, nothing more.
    const timeline = within(screen.getByRole('region', { name: 'Timeline' }));
    expect(
      within(timeline.getByRole('list', { name: 'Timeline' })).getAllByRole(
        'listitem',
      ),
    ).toHaveLength(25);

    await userEvent.click(
      within(
        screen.getByRole('navigation', { name: 'Events pagination' }),
      ).getByRole('button', { name: 'Next' }),
    );
    await waitFor(() => {
      expect(bodyRows('Events')).toHaveLength(5);
    });
    expect(apiRequests().at(-1)).toBe(`${DETAIL}/events?page=2&page_size=25`);
    expect(router.history.location.search).toBe('?open=events&ev_page=2');

    // Closing drops the section's URL keys and requests nothing.
    const before = apiRequests().length;
    await userEvent.click(sectionToggle('Events'));
    await waitFor(() => {
      expect(router.history.location.search).toBe('');
    });
    expect(screen.queryByRole('table', { name: 'Events' })).not.toBeInTheDocument();
    expect(apiRequests()).toHaveLength(before);
  });

  it('reproduces exactly the open sections of a deep link', async () => {
    mockIdentity.seedSample();
    await openDetail(
      `/admin/visitor-profiles/${V1}?open=ips,events,regenerations,bogus&ev_page=2&ev_sort_by=slug`,
    );
    await screen.findByRole('table', { name: 'IP networks' });
    await screen.findByRole('table', { name: 'Events' });
    expect([...apiRequests()].sort()).toEqual(
      [
        DETAIL,
        `${DETAIL}/events?page=2&page_size=25`,
        `${DETAIL}/ips?page=1&page_size=25`,
      ].sort(),
    );
    expect(sectionToggle('Fingerprints')).toHaveAttribute(
      'aria-expanded',
      'false',
    );
  });

  it('cross-links related records by surrogate id only, networks shown coarse', async () => {
    mockIdentity.seedSample();
    await openDetail(`/admin/visitor-profiles/${V1}?open=fingerprints,ips`);
    const fingerprints = await screen.findByRole('table', {
      name: 'Fingerprints',
    });
    expect(
      within(fingerprints).getByRole('link', {
        name: `Fingerprint ${F1.slice(0, 8)}…`,
      }),
    ).toHaveAttribute('href', `/admin/fingerprints/${F1}`);

    const ips = await screen.findByRole('table', { name: 'IP networks' });
    expect(ips).toHaveTextContent('Coarse network: 203.0.113.0/24');
    expect(ips).toHaveTextContent('Coarse network: 198.51.100.0/24');
    expect(
      within(ips)
        .getAllByRole('link')
        .map((link) => link.getAttribute('href')),
    ).toEqual([
      `/admin/ips/${mockIdentityId('ip', 1)}`,
      `/admin/ips/${mockIdentityId('ip', 2)}`,
    ]);
    // Following a cross-link is the only way to read the other record.
    expect(
      identityRequests().filter(
        (path) => path.startsWith('/fingerprints') || path.startsWith('/ips'),
      ),
    ).toEqual([]);
  });

  it('keeps the page and the other sections when one section is throttled', async () => {
    mockIdentity.seedSample();
    await openDetail();
    mockIdentity.rateLimit(1);
    await userEvent.click(sectionToggle('Fingerprints'));
    expect(await screen.findByText(RETRY)).toBeInTheDocument();

    // The record and the other sections are unaffected.
    expect(
      screen.getByRole('group', { name: 'Visitor profile metrics' }),
    ).toBeInTheDocument();
    await userEvent.click(sectionToggle('IP networks'));
    expect(
      await screen.findByRole('table', { name: 'IP networks' }),
    ).toBeInTheDocument();
    expect(screen.getAllByText(RETRY)).toHaveLength(1);
    expect(
      screen.queryByRole('table', { name: 'Fingerprints' }),
    ).not.toBeInTheDocument();

    // Retrying is explicit, and local to the section.
    const section = sectionToggle('Fingerprints').closest(
      '[data-section]',
    ) as HTMLElement;
    await userEvent.click(
      within(section).getByRole('button', { name: 'Try again' }),
    );
    expect(
      await screen.findByRole('table', { name: 'Fingerprints' }),
    ).toBeInTheDocument();
    expect(apiRequests()).toEqual([
      DETAIL,
      `${DETAIL}/fingerprints?page=1&page_size=25`,
      `${DETAIL}/ips?page=1&page_size=25`,
      `${DETAIL}/fingerprints?page=1&page_size=25`,
    ]);
  });

  it('shows a section error without touching the rest of the page', async () => {
    mockIdentity.seedSample();
    server.use(
      http.get(apiPath(`${LIST}/:id/events`), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json(
          { error: { code: 'internal_error', message: 'boom' } },
          { status: 500 },
        );
      }),
    );
    await openDetail(`/admin/visitor-profiles/${V1}?open=events,ips`);
    expect(
      await screen.findByRole('table', { name: 'IP networks' }),
    ).toBeInTheDocument();
    const section = sectionToggle('Events').closest(
      '[data-section]',
    ) as HTMLElement;
    expect(
      await within(section).findByText(
        'The server failed to complete the request. Try again.',
      ),
    ).toBeInTheDocument();
    expect(
      screen.getByRole('group', { name: 'Visitor profile metrics' }),
    ).toBeInTheDocument();
  });

  it('shows an empty related list as an empty state, not as an error', async () => {
    // What the real server answers today for every related list: a
    // profile with nothing recorded beside it.
    mockIdentity.seed({ visitors: makeVisitorProfiles(1) });
    await openDetail(`/admin/visitor-profiles/${V1}`);
    for (const [title, empty] of [
      ['Events', 'No events to show'],
      ['IP networks', 'No IP networks to show'],
      ['Fingerprints', 'No fingerprints to show'],
    ] as const) {
      await userEvent.click(sectionToggle(title));
      const section = sectionToggle(title).closest(
        '[data-section]',
      ) as HTMLElement;
      expect(await within(section).findByText(empty)).toBeInTheDocument();
      expect(
        within(section).getByText(
          'Nothing is recorded for this visitor profile, or it is no longer retained.',
        ),
      ).toBeInTheDocument();
      expect(within(section).queryByRole('alert')).not.toBeInTheDocument();
    }
    expect(
      within(screen.getByRole('region', { name: 'Timeline' })).getByText(
        'The opened sections hold no rows.',
      ),
    ).toBeInTheDocument();
  });

  it('refuses a record that carries a digest', async () => {
    server.use(
      http.get(apiPath(`${LIST}/:id`), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          ...makeVisitorProfiles(1)[0],
          visitor_id_hash: 'ab'.repeat(32),
          related: { fingerprints_total: 0, ips_total: 0, events_total: 0 },
        });
      }),
    );
    renderApp(`/admin/visitor-profiles/${V1}`);
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(document.body.textContent).not.toMatch(/(ab){32}/);
  });
});
