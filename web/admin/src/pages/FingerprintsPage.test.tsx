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
import {
  FINGERPRINT_SIGNAL_LABELS,
  FINGERPRINT_SIGNAL_NAMES,
} from '../model/fingerprint';
import { apiPath } from '../test/msw/handlers';
import {
  makeFingerprints,
  MOCK_IDENTITY_RETRY_AFTER_SECONDS,
  mockIdentity,
  mockIdentityId,
} from '../test/msw/identity';
import { mockBackend } from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp } from '../test/renderApp';

vi.setConfig({ testTimeout: 20_000 });

const LIST = '/fingerprints';
const DEFAULT_QUERY = {
  page: '1',
  page_size: '50',
  sort_by: 'last_seen_at',
  sort_direction: 'desc',
};
const F1 = mockIdentityId('fingerprint', 1);
const F2 = mockIdentityId('fingerprint', 2);
const V1 = mockIdentityId('visitor', 1);
const DETAIL = `${LIST}/${F1}`;
const XSS = '<img src=x onerror=alert(1)>';
const RETRY = `This session sent too many requests. Try again in ${String(MOCK_IDENTITY_RETRY_AFTER_SECONDS)} s.`;

async function openList(path = '/admin/fingerprints') {
  const view = renderApp(path);
  await screen.findByRole('table', { name: 'Fingerprints' });
  return view;
}

async function openDetail(path = `/admin/fingerprints/${F1}`) {
  const view = renderApp(path);
  await screen.findByRole('group', { name: 'Fingerprint metrics' });
  return view;
}

function lastListQuery(): Record<string, string> {
  return queryOf(identityRequests().at(-1));
}

describe('Fingerprints: list', () => {
  it('says that nothing may have been collected yet when the list is empty', async () => {
    renderApp('/admin/fingerprints');
    expect(
      await screen.findByText('No fingerprints to show'),
    ).toBeInTheDocument();
    expect(
      screen.getByText(/No identity data has been collected yet, or none/),
    ).toBeInTheDocument();
    expect(apiRequests()).toEqual([
      `${LIST}?page=1&page_size=50&sort_by=last_seen_at&sort_direction=desc`,
    ]);
  });

  it('lists fingerprints by surrogate id with provider and confidence as stored', async () => {
    mockIdentity.seed({ fingerprints: makeFingerprints(3) });
    await openList();
    const first = bodyRows('Fingerprints')[0] as HTMLElement;
    expect(
      within(first).getByRole('link', {
        name: `Fingerprint ${F1.slice(0, 8)}…`,
      }),
    ).toHaveAttribute('href', `/admin/fingerprints/${F1}`);
    expect(
      within(first).getByRole('link', {
        name: `Visitor profile ${V1.slice(0, 8)}…`,
      }),
    ).toHaveAttribute('href', `/admin/visitor-profiles/${V1}`);
    expect(first).toHaveTextContent('thumbmark');
    // Identity computed in the browser is labelled, in words.
    expect(first).toHaveTextContent('thumbmarkClient-reported');
    // The stored number: not a percentage, not rounded.
    expect(first).toHaveTextContent('0.5');
    expect(first.textContent).not.toContain('%');
    // The level is the headline: its column comes before the score's.
    const headers = within(screen.getByRole('table', { name: 'Fingerprints' }))
      .getAllByRole('columnheader')
      .map((header) => header.textContent.replace(/[↕▲▼]/g, '').trim());
    expect(headers.indexOf('Risk')).toBeGreaterThan(-1);
    expect(headers.indexOf('Risk')).toBeLessThan(headers.indexOf('Risk score'));
    // A provider the server verifies carries no such label.
    const rows = bodyRows('Fingerprints');
    const pro = rows.find((row) => row.textContent.includes('fingerprint_pro'));
    expect(pro).toBeDefined();
    expect(pro?.textContent).not.toContain('Client-reported');
    const noop = rows.find((row) => row.textContent.includes('noop'));
    expect(noop).toHaveTextContent('noopClient-reported');
    expect(first.textContent).not.toContain(F1);
    expect(identityRequests()).toHaveLength(1);
  });

  it('sorts by the allowlisted fields, confidence included', async () => {
    mockIdentity.seed({ fingerprints: makeFingerprints(4) });
    await openList();
    expect(sortableHeaders('Fingerprints')).toEqual([
      'Confidence',
      'First seen',
      'Last seen',
      'Redirects',
      'Risk score',
    ]);
    await userEvent.click(
      within(screen.getByRole('table', { name: 'Fingerprints' })).getByRole(
        'button',
        { name: /Confidence/ },
      ),
    );
    await waitFor(() => {
      expect(lastListQuery()).toEqual({
        ...DEFAULT_QUERY,
        sort_by: 'confidence',
      });
    });
  });

  it('filters by provider and risk level, from fixed lists, under the wire names', async () => {
    mockIdentity.seed({ fingerprints: makeFingerprints(12) });
    const { router } = await openList();
    const bar = within(
      screen.getByRole('search', { name: 'Fingerprints filters' }),
    );
    expect(bar.getAllByRole('combobox')).toHaveLength(2);
    expect(bar.queryByRole('textbox')).not.toBeInTheDocument();
    expect(
      within(bar.getByRole('combobox', { name: 'Provider' }))
        .getAllByRole('option')
        .map((option) => option.getAttribute('value')),
    ).toEqual(['', 'noop', 'thumbmark', 'fingerprint_pro']);

    await userEvent.selectOptions(
      bar.getByRole('combobox', { name: 'Provider' }),
      'thumbmark',
    );
    await waitFor(() => {
      expect(lastListQuery()).toEqual({
        ...DEFAULT_QUERY,
        provider: 'thumbmark',
      });
    });
    await userEvent.selectOptions(
      bar.getByRole('combobox', { name: 'Risk level' }),
      'medium',
    );
    await waitFor(() => {
      expect(lastListQuery()).toEqual({
        ...DEFAULT_QUERY,
        provider: 'thumbmark',
        risk_level: 'medium',
      });
    });
    expect(
      Object.fromEntries(new URLSearchParams(router.history.location.search)),
    ).toEqual({ provider: 'thumbmark', risk_level: 'medium' });

    await userEvent.click(bar.getByRole('button', { name: 'Clear filters' }));
    await waitFor(() => {
      expect(router.history.location.search).toBe('');
    });
    // Back to the unfiltered list (still fresh in the cache: no request).
    await waitFor(() => {
      expect(bodyRows('Fingerprints')).toHaveLength(12);
    });
    expect(
      bar.queryByRole('button', { name: 'Clear filters' }),
    ).not.toBeInTheDocument();
  });

  it('drops values outside the enumerations and anything undeclared', async () => {
    mockIdentity.seed({ fingerprints: makeFingerprints(2) });
    await openList(
      `/admin/fingerprints?provider=acme&risk_level=${'ab'.repeat(32)}&q=x` +
        `&fingerprint_id=${F1}&sort_by=provider`,
    );
    expect(identityRequests()).toHaveLength(1);
    expect(lastListQuery()).toEqual(DEFAULT_QUERY);
  });

  it('keeps the earlier page, marked stale, when the next page is rate limited', async () => {
    mockIdentity.seed({ fingerprints: makeFingerprints(60) });
    await openList();
    mockIdentity.rateLimit(1);
    await userEvent.click(screen.getByRole('button', { name: 'Next' }));
    expect(await screen.findByText(RETRY)).toBeInTheDocument();
    expect(screen.getByRole('table', { name: 'Fingerprints' })).toHaveAttribute(
      'data-stale',
      'true',
    );
    expect(bodyRows('Fingerprints')).toHaveLength(50);
  });

  it('refuses a row that carries a digest of the fingerprint', async () => {
    server.use(
      http.get(apiPath(LIST), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          items: [
            { ...makeFingerprints(1)[0], fingerprint_hash: 'ab'.repeat(32) },
          ],
          total: 1,
          page: 1,
          page_size: 50,
        });
      }),
    );
    renderApp('/admin/fingerprints');
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(document.body.textContent).not.toMatch(/(ab){32}/);
  });
});

describe('Fingerprint: addressing', () => {
  it.each(['abc', 'ab'.repeat(32), F1.toUpperCase(), `${F1.slice(0, 31)}%2F`])(
    'shows the invalid-address state for %s and requests nothing',
    async (id) => {
      renderApp(`/admin/fingerprints/${id}?open=events`);
      expect(
        await screen.findByRole('heading', {
          level: 1,
          name: 'Invalid fingerprint address',
        }),
      ).toBeInTheDocument();
      expect(apiRequests()).toEqual([]);
    },
  );

  it('shows the not-found state for an unknown id', async () => {
    const unknown = mockIdentityId('fingerprint', 4242);
    renderApp(`/admin/fingerprints/${unknown}`);
    expect(
      await screen.findByText('Fingerprint not found'),
    ).toBeInTheDocument();
    expect(apiRequests()).toEqual([`${LIST}/${unknown}`]);
  });
});

describe('Fingerprint: detail', () => {
  it('shows provider, confidence, risk with reasons and the allowlisted signals from one request', async () => {
    mockIdentity.seedSample();
    await openDetail();
    expect(apiRequests()).toEqual([DETAIL]);

    const details = within(screen.getByLabelText('Fingerprint details'));
    expect(details.getByText('thumbmark')).toBeInTheDocument();
    expect(details.getByText('Client-reported')).toBeInTheDocument();
    expect(details.getByText('0.5')).toBeInTheDocument();
    expect(
      details.getByRole('link', { name: `Visitor profile ${V1.slice(0, 8)}…` }),
    ).toHaveAttribute('href', `/admin/visitor-profiles/${V1}`);

    const risk = within(screen.getByRole('region', { name: 'Risk' }));
    expect(risk.getByRole('group', { name: 'Risk' })).toHaveTextContent(
      'Medium risk',
    );
    // The level first, then the score.
    expect(risk.getByRole('group', { name: 'Risk' }).textContent).toBe(
      'Medium riskScore 40',
    );
    // The analyzer's codes, in words.
    expect(
      within(risk.getByRole('list', { name: 'Risk reasons' }))
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual([
      'Virtual machine reported',
      'VPN, proxy, Tor, relay or datacenter network',
    ]);
    // Client-reported identity is not presented as certain.
    expect(risk.getByRole('note')).toHaveTextContent(
      /Low-confidence identity: .* not verified by the server\. .* a hint - not as proof/,
    );

    const signals = within(screen.getByRole('region', { name: 'Signals' }));
    expect(
      signals.getAllByRole('term').map((term) => term.textContent),
    ).toEqual(
      FINGERPRINT_SIGNAL_NAMES.map((name) => FINGERPRINT_SIGNAL_LABELS[name]),
    );
    // Flags are stored as "1" / "0" and read "Yes" / "No".
    expect(
      signals
        .getAllByRole('definition')
        .map((definition) => definition.textContent),
    ).toEqual([
      'ExampleBrowser',
      '120',
      'ExampleOS',
      'desktop',
      '0.5',
      'No',
      'No',
      'Yes',
      'No',
      'No',
      'No',
      'No',
      'No',
      '0',
      '0',
      'No',
      'Yes',
      'No',
    ]);
  });

  it('does not label a fingerprint of a verifying provider as client-reported', async () => {
    const [fingerprint] = makeFingerprints(2).slice(1);
    expect(fingerprint?.provider).toBe('fingerprint_pro');
    mockIdentity.seed({ fingerprints: makeFingerprints(2) });
    renderApp(`/admin/fingerprints/${F2}`);
    await screen.findByRole('group', { name: 'Fingerprint metrics' });
    expect(screen.queryByText('Client-reported')).not.toBeInTheDocument();
    expect(screen.queryByRole('note')).not.toBeInTheDocument();
  });

  it('treats absent signals and empty reasons as ordinary states', async () => {
    mockIdentity.seedSample();
    renderApp(`/admin/fingerprints/${F2}`);
    await screen.findByRole('group', { name: 'Fingerprint metrics' });
    expect(
      screen.getByText('No signals recorded for this fingerprint.'),
    ).toBeInTheDocument();
    expect(screen.getByText('No risk reasons recorded.')).toBeInTheDocument();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });

  it('opens events, networks and regenerations independently, each with one request', async () => {
    mockIdentity.seedSample();
    const { router } = await openDetail();
    for (const title of ['Events', 'IP networks', 'Fingerprint regenerations']) {
      expect(sectionToggle(title)).toHaveAttribute('aria-expanded', 'false');
    }

    await userEvent.click(sectionToggle('Fingerprint regenerations'));
    await screen.findByRole('table', { name: 'Fingerprint regenerations' });
    expect(bodyRows('Fingerprint regenerations')).toHaveLength(2);
    // A regeneration row is its time alone (`{occurred_at}` on the wire):
    // one column, and no id of anything.
    expect(
      within(
        screen.getByRole('table', { name: 'Fingerprint regenerations' }),
      )
        .getAllByRole('columnheader')
        .map((header) => header.textContent),
    ).toEqual(['Time']);
    expect(apiRequests()).toEqual([
      DETAIL,
      `${DETAIL}/regenerations?page=1&page_size=25`,
    ]);

    await userEvent.click(sectionToggle('IP networks'));
    const ips = await screen.findByRole('table', { name: 'IP networks' });
    expect(ips).toHaveTextContent('Coarse network: 203.0.113.0/24');
    expect(apiRequests()).toEqual([
      DETAIL,
      `${DETAIL}/regenerations?page=1&page_size=25`,
      `${DETAIL}/ips?page=1&page_size=25`,
    ]);
    expect(router.history.location.search).toBe('?open=ips%2Cregenerations');

    // The timeline merges what is open: two regenerations, two networks.
    const timeline = within(screen.getByRole('region', { name: 'Timeline' }));
    expect(
      within(timeline.getByRole('list', { name: 'Timeline' }))
        .getAllByRole('listitem')
        .map((item) => item.getAttribute('data-kind'))
        .sort(),
    ).toEqual(['ip', 'ip', 'regeneration', 'regeneration']);
  });

  it('keeps the record when a section is throttled, and a refused section alone', async () => {
    mockIdentity.seedSample();
    await openDetail();
    mockIdentity.rateLimit(1);
    await userEvent.click(sectionToggle('Events'));
    expect(await screen.findByText(RETRY)).toBeInTheDocument();
    expect(
      screen.getByRole('region', { name: 'Signals' }),
    ).toHaveTextContent('ExampleOS');
    await userEvent.click(sectionToggle('IP networks'));
    await screen.findByRole('table', { name: 'IP networks' });
    expect(screen.getAllByText(RETRY)).toHaveLength(1);
  });

  it('never shows a signal outside the allowlist, even if a server sent one', async () => {
    // Release builds have no schema: the panel itself must hold the line.
    // In this (development) build the strict schema refuses the body.
    server.use(
      http.get(apiPath(`${LIST}/:id`), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          ...makeFingerprints(1)[0],
          signals: [{ name: 'canvas_hash', value: 'raw-canvas-component' }],
          risk_reasons: [],
        });
      }),
    );
    renderApp(`/admin/fingerprints/${F1}`);
    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(document.body.textContent).not.toMatch(/raw-canvas|canvas_hash/);
  });

  it('renders hostile provider, reason and signal text inertly', async () => {
    server.use(
      http.get(apiPath(`${LIST}/:id`), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          ...makeFingerprints(1)[0],
          provider: XSS,
          signals: [{ name: 'os_family', value: XSS }],
          risk_reasons: [XSS],
        });
      }),
    );
    await openDetail();
    const main = screen.getByRole('main');
    expect(main.querySelector('img')).toBeNull();
    expect(within(main).getAllByText(XSS).length).toBeGreaterThanOrEqual(3);
  });
});
