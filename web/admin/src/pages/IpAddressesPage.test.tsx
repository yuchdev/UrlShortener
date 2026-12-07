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
  makeIps,
  MOCK_IDENTITY_RETRY_AFTER_SECONDS,
  mockIdentity,
  mockIdentityId,
} from '../test/msw/identity';
import { mockBackend } from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp } from '../test/renderApp';

vi.setConfig({ testTimeout: 20_000 });

const LIST = '/ips';
const DEFAULT_QUERY = {
  page: '1',
  page_size: '50',
  sort_by: 'last_seen_at',
  sort_direction: 'desc',
};
const IP1 = mockIdentityId('ip', 1);
const F1 = mockIdentityId('fingerprint', 1);
const V1 = mockIdentityId('visitor', 1);
const DETAIL = `${LIST}/${IP1}`;
const RETRY = `This session sent too many requests. Try again in ${String(MOCK_IDENTITY_RETRY_AFTER_SECONDS)} s.`;
/** A dotted quad that is not followed by a prefix length. */
const FULL_IPV4 = /\b\d{1,3}(?:\.\d{1,3}){3}\b(?!\/)/;

async function openList(path = '/admin/ips') {
  const view = renderApp(path);
  await screen.findByRole('table', { name: 'IP networks' });
  return view;
}

async function openDetail(path = `/admin/ips/${IP1}`) {
  const view = renderApp(path);
  await screen.findByRole('group', { name: 'IP network metrics' });
  return view;
}

function lastListQuery(): Record<string, string> {
  return queryOf(identityRequests().at(-1));
}

describe('IP addresses: list', () => {
  it('says that nothing may have been collected yet when the list is empty', async () => {
    renderApp('/admin/ips');
    expect(await screen.findByText('No IP networks to show')).toBeInTheDocument();
    expect(
      screen.getByText(/No identity data has been collected yet, or none/),
    ).toBeInTheDocument();
    expect(
      screen.getByRole('heading', { level: 1, name: 'IP Addresses' }),
    ).toBeInTheDocument();
    expect(apiRequests()).toEqual([
      `${LIST}?page=1&page_size=50&sort_by=last_seen_at&sort_direction=desc`,
    ]);
  });

  it('shows coarse networks exactly as received, named networks, never an address', async () => {
    mockIdentity.seed({ ips: makeIps(4) });
    await openList();
    const table = screen.getByRole('table', { name: 'IP networks' });
    expect(
      within(table).getByRole('columnheader', { name: 'Network (coarse)' }),
    ).toBeInTheDocument();
    expect(
      within(table)
        .getAllByTestId('sensitive-value')
        .map((value) => value.textContent),
    ).toEqual([
      '203.0.113.0/24',
      '198.51.100.0/24',
      '192.0.2.0/24',
      '2001:db8:4::/48',
    ]);
    const first = bodyRows('IP networks')[0] as HTMLElement;
    expect(first).toHaveTextContent('Coarse network: 203.0.113.0/24');
    expect(
      within(first).getByRole('link', { name: `IP network ${IP1.slice(0, 8)}…` }),
    ).toHaveAttribute('href', `/admin/ips/${IP1}`);
    // No full address anywhere on the page, and nothing to reveal one.
    expect(screen.getByRole('main').textContent).not.toMatch(FULL_IPV4);
    // The only buttons of a row copy the record's surrogate id.
    expect(
      within(table)
        .getAllByRole('button')
        .filter((button) => !button.closest('th'))
        .map((button) => button.getAttribute('aria-label') ?? '')
        .filter((name) => !name.startsWith('Copy full ID of IP network ')),
    ).toEqual([]);
    expect(identityRequests()).toHaveLength(1);
  });

  it('sorts and filters with the declared parameters only', async () => {
    mockIdentity.seed({ ips: makeIps(8) });
    const { router } = await openList('/admin/ips?provider=noop&q=203.0.113');
    expect(lastListQuery()).toEqual(DEFAULT_QUERY);
    expect(sortableHeaders('IP networks')).toEqual([
      'First seen',
      'Last seen',
      'Redirects',
      'Risk score',
    ]);
    const bar = within(
      screen.getByRole('search', { name: 'IP networks filters' }),
    );
    expect(bar.getAllByRole('combobox')).toHaveLength(1);
    expect(bar.queryByRole('textbox')).not.toBeInTheDocument();

    await userEvent.selectOptions(
      bar.getByRole('combobox', { name: 'Risk level' }),
      'critical',
    );
    await waitFor(() => {
      expect(lastListQuery()).toEqual({
        ...DEFAULT_QUERY,
        risk_level: 'critical',
      });
    });
    await userEvent.click(
      within(screen.getByRole('table', { name: 'IP networks' })).getByRole(
        'button',
        { name: /Risk score/ },
      ),
    );
    await waitFor(() => {
      expect(lastListQuery()).toEqual({
        ...DEFAULT_QUERY,
        risk_level: 'critical',
        sort_by: 'current_risk_score',
      });
    });
    expect(new URLSearchParams(router.history.location.search).get('q')).toBe(
      '203.0.113',
    );
    // Whatever stays in the address bar, it was never sent.
    for (const path of identityRequests()) {
      expect(path).not.toMatch(/[?&](q|provider)=/);
    }
  });

  it('says when to retry after a 429 and keeps the rows', async () => {
    mockIdentity.seed({ ips: makeIps(3) });
    await openList();
    mockIdentity.rateLimit(1);
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    expect(await screen.findByText(RETRY)).toBeInTheDocument();
    expect(bodyRows('IP networks')).toHaveLength(3);
  });

  it.each([
    ['a digest of the address', { ip_hash: 'ab'.repeat(32) }],
    ['a null placeholder', { ip_coarse: null }],
    ['an undeclared full address field', { ip: '203.0.113.7' }],
  ])('refuses a row that carries %s', async (_name, extra) => {
    server.use(
      http.get(apiPath(LIST), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          items: [{ ...makeIps(1)[0], ...extra }],
          total: 1,
          page: 1,
          page_size: 50,
        });
      }),
    );
    renderApp('/admin/ips');
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(document.body.textContent).not.toMatch(/(ab){32}|203\.0\.113\.7/);
  });
});

describe('IP address: addressing', () => {
  it.each(['203.0.113.7', '203.0.113.0%2F24', 'ab'.repeat(32), 'c1'])(
    'shows the invalid-address state for %s and requests nothing',
    async (id) => {
      renderApp(`/admin/ips/${id}`);
      expect(
        await screen.findByRole('heading', {
          level: 1,
          name: 'Invalid IP network address',
        }),
      ).toBeInTheDocument();
      // An address typed into the URL is neither sent nor repeated.
      expect(screen.getByRole('main').textContent).not.toContain('203.0.113');
      expect(apiRequests()).toEqual([]);
    },
  );

  it('shows the not-found state for an unknown id', async () => {
    const unknown = mockIdentityId('ip', 777);
    renderApp(`/admin/ips/${unknown}`);
    expect(await screen.findByText('IP network not found')).toBeInTheDocument();
    expect(apiRequests()).toEqual([`${LIST}/${unknown}`]);
  });
});

describe('IP address: detail', () => {
  it('shows the coarse network as received, copyable as displayed, from one request', async () => {
    mockIdentity.seedSample();
    const user = userEvent.setup();
    await openDetail();
    expect(apiRequests()).toEqual([DETAIL]);

    const details = within(screen.getByLabelText('IP network details'));
    expect(details.getByTestId('sensitive-value').textContent).toBe(
      '203.0.113.0/24',
    );
    expect(screen.getByRole('main').textContent).not.toMatch(FULL_IPV4);
    await user.click(
      details.getByRole('button', {
        name: 'Copy Coarse network 203.0.113.0/24',
      }),
    );
    await expect(navigator.clipboard.readText()).resolves.toBe(
      '203.0.113.0/24',
    );
    expect(details.getByRole('group', { name: 'Risk' })).toHaveTextContent(
      'Medium risk',
    );
    for (const title of ['Events', 'Fingerprints', 'Visitor profiles']) {
      expect(sectionToggle(title)).toHaveAttribute('aria-expanded', 'false');
      await user.hover(sectionToggle(title));
    }
    expect(apiRequests()).toEqual([DETAIL]);
  });

  it('traverses to events, fingerprints and visitor profiles by explicit steps, by id only', async () => {
    mockIdentity.seedSample();
    await openDetail();

    await userEvent.click(sectionToggle('Visitor profiles'));
    const visitors = await screen.findByRole('table', {
      name: 'Visitor profiles',
    });
    expect(
      within(visitors).getByRole('link', {
        name: `Visitor profile ${V1.slice(0, 8)}…`,
      }),
    ).toHaveAttribute('href', `/admin/visitor-profiles/${V1}`);

    await userEvent.click(sectionToggle('Fingerprints'));
    const fingerprints = await screen.findByRole('table', {
      name: 'Fingerprints',
    });
    expect(
      within(fingerprints).getByRole('link', {
        name: `Fingerprint ${F1.slice(0, 8)}…`,
      }),
    ).toHaveAttribute('href', `/admin/fingerprints/${F1}`);

    await userEvent.click(sectionToggle('Events'));
    await screen.findByRole('table', { name: 'Events' });
    expect(bodyRows('Events')).toHaveLength(15);
    expect(
      within(bodyRows('Events')[0] as HTMLElement).getByRole('link'),
    ).toHaveAttribute('href', '/admin/url-pairs/promo');

    expect(apiRequests()).toEqual([
      DETAIL,
      `${DETAIL}/visitors?page=1&page_size=25`,
      `${DETAIL}/fingerprints?page=1&page_size=25`,
      `${DETAIL}/events?page=1&page_size=25`,
    ]);
    // The other records themselves were never read.
    expect(
      identityRequests().filter((path) => !path.startsWith(LIST)),
    ).toEqual([]);
  });

  it('follows a cross-link as a navigation that reads only the target record', async () => {
    mockIdentity.seedSample();
    await openDetail(`/admin/ips/${IP1}?open=fingerprints`);
    const fingerprints = await screen.findByRole('table', {
      name: 'Fingerprints',
    });
    const before = apiRequests().length;
    await userEvent.click(
      within(fingerprints).getByRole('link', {
        name: `Fingerprint ${F1.slice(0, 8)}…`,
      }),
    );
    await screen.findByRole('group', { name: 'Fingerprint metrics' });
    expect(apiRequests().slice(before)).toEqual([`/fingerprints/${F1}`]);
  });

  it('keeps the record when a section is throttled', async () => {
    mockIdentity.seedSample();
    await openDetail();
    mockIdentity.rateLimit(1);
    await userEvent.click(sectionToggle('Events'));
    expect(await screen.findByText(RETRY)).toBeInTheDocument();
    expect(
      within(screen.getByLabelText('IP network details')).getByTestId(
        'sensitive-value',
      ),
    ).toHaveTextContent('203.0.113.0/24');
    await userEvent.click(sectionToggle('Fingerprints'));
    await screen.findByRole('table', { name: 'Fingerprints' });
  });

  it('refuses a record that carries a digest or a full address', async () => {
    server.use(
      http.get(apiPath(`${LIST}/:id`), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          ...makeIps(1)[0],
          ip_hash: 'ab'.repeat(32),
          ip_full: '203.0.113.7',
        });
      }),
    );
    renderApp(`/admin/ips/${IP1}`);
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(document.body.textContent).not.toMatch(/(ab){32}|203\.0\.113\.7/);
  });
});
