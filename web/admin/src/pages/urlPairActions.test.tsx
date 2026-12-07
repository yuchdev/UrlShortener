import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import { apiPath } from '../test/msw/handlers';
import {
  apiErrorResponse,
  MOCK_MUTATION_RETRY_AFTER_SECONDS,
  MOCK_PASSPHRASE,
  mockBackend,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { makeUrlPair, mockUrlPairs } from '../test/msw/urlPairs';
import { renderApp } from '../test/renderApp';

const API = '/admin/api/v1';
const LIST = `${API}/url-pairs`;
const PROMO = `${API}/url-pairs/promo`;

vi.setConfig({ testTimeout: 20_000 });

/** Three links: two active, one disabled; small, so tests stay fast. */
function seed(): void {
  mockUrlPairs.seed([
    makeUrlPair(1, { slug: 'promo', short_url: 'https://sho.rt/promo' }),
    makeUrlPair(2, { slug: 'docs', short_url: 'https://sho.rt/docs' }),
    makeUrlPair(3, {
      slug: 'old-link',
      short_url: 'https://sho.rt/old-link',
      status: 'disabled',
    }),
  ]);
}

function rowOf(slug: string): HTMLElement | null {
  const table = screen.queryByRole('table', { name: 'URL pairs' });
  if (table === null) {
    return null;
  }
  return (
    within(table)
      .queryAllByRole('row')
      .find((row) => row.querySelector('td')?.textContent === slug) ?? null
  );
}

async function openList(path = '/admin/url-pairs', as?: 'read-only') {
  seed();
  const view = renderApp(path, as === undefined ? {} : { as });
  await screen.findByRole('table', { name: 'URL pairs' });
  return view;
}

function patchRequests() {
  return mockBackend.requests.filter((entry) => entry.method === 'PATCH');
}

describe('URL pairs: navigation', () => {
  it('opens the detail page from the short code and deep-links to it', async () => {
    const { router } = await openList();
    await userEvent.click(screen.getByRole('link', { name: 'promo' }));

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Link promo' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/url-pairs/promo');
    await screen.findByRole('region', { name: 'Link' });
    expect(mockBackend.requestsTo('GET', PROMO)).toHaveLength(1);
  });

  it('links each row to its analytics page', async () => {
    const { router } = await openList();
    await userEvent.click(
      screen.getByRole('link', { name: 'Analytics for docs' }),
    );
    expect(
      await screen.findByRole('heading', { level: 1, name: 'Link docs' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe(
      '/admin/analytics/links/docs',
    );
  });
});

describe('URL pairs: open short link', () => {
  it('offers it only for http(s) short URLs, in a new tab, never the target', async () => {
    mockUrlPairs.seed([
      makeUrlPair(1, { slug: 'promo', short_url: 'https://sho.rt/promo' }),
      makeUrlPair(2, { slug: 'plain', short_url: 'http://sho.rt/r/plain' }),
      makeUrlPair(3, { slug: 'script', short_url: 'javascript:alert(1)' }),
      makeUrlPair(4, { slug: 'other', short_url: 'https://sho.rt/else' }),
      makeUrlPair(5, { slug: 'creds', short_url: 'https://a:b@sho.rt/creds' }),
      makeUrlPair(6, { slug: 'relative', short_url: '/relative' }),
    ]);
    renderApp('/admin/url-pairs');
    await screen.findByRole('table', { name: 'URL pairs' });

    const open = screen.getAllByRole('link', { name: /^Open short link/ });
    expect(open.map((link) => link.getAttribute('href'))).toEqual([
      // Newest first.
      'http://sho.rt/r/plain',
      'https://sho.rt/promo',
    ]);
    for (const link of open) {
      expect(link).toHaveAttribute('target', '_blank');
      expect(link).toHaveAttribute('rel', 'noopener noreferrer');
    }
    // No anchor anywhere leads to a target URL or carries a script scheme.
    for (const link of screen.getAllByRole('link')) {
      const href = link.getAttribute('href') ?? '';
      expect(href).not.toContain('example.com');
      expect(href.toLowerCase()).not.toContain('javascript:');
    }
  });
});

describe('URL pairs: disable', () => {
  it('asks for confirmation naming the slug; cancelling sends nothing and returns focus', async () => {
    await openList();
    const trigger = screen.getByRole('button', { name: 'Disable promo' });
    await userEvent.click(trigger);

    const dialog = screen.getByRole('dialog', { name: 'Disable this link?' });
    expect(dialog).toHaveAttribute('aria-modal', 'true');
    expect(dialog).toHaveAccessibleDescription(/promo/);
    expect(within(dialog).getByRole('button', { name: 'Cancel' })).toHaveFocus();

    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(trigger).toHaveFocus();
    expect(patchRequests()).toHaveLength(0);
  });

  it('keeps focus inside the dialog and closes on Escape', async () => {
    await openList();
    const trigger = screen.getByRole('button', { name: 'Disable promo' });
    await userEvent.click(trigger);
    const dialog = screen.getByRole('dialog');
    const cancel = within(dialog).getByRole('button', { name: 'Cancel' });
    const confirm = within(dialog).getByRole('button', {
      name: 'Disable link',
    });

    await userEvent.tab();
    expect(confirm).toHaveFocus();
    await userEvent.tab();
    expect(cancel).toHaveFocus();
    await userEvent.tab({ shift: true });
    expect(confirm).toHaveFocus();

    await userEvent.keyboard('{Escape}');
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(trigger).toHaveFocus();
    expect(patchRequests()).toHaveLength(0);
  });

  it('sends exactly {"enabled":false} once, shows the change only after the server confirms, and refetches', async () => {
    await openList();
    const listsBefore = mockBackend.requestsTo('GET', LIST).length;
    const release = mockUrlPairs.holdPatches();

    await userEvent.click(screen.getByRole('button', { name: 'Disable promo' }));
    const dialog = screen.getByRole('dialog');
    const confirm = within(dialog).getByRole('button', {
      name: 'Disable link',
    });
    // A double click, then one more for good measure.
    await userEvent.dblClick(confirm);
    await userEvent.click(confirm);

    // In flight: progress is shown, nothing has changed on screen.
    await waitFor(() => {
      expect(confirm).toHaveAttribute('aria-disabled', 'true');
    });
    expect(confirm).toHaveTextContent('Disabling…');
    expect(within(rowOf('promo') as HTMLElement).getByText('active')).toBeInTheDocument();
    expect(screen.getByTestId('link-action-status')).toHaveTextContent('');
    expect(mockBackend.requestsTo('GET', LIST)).toHaveLength(listsBefore);

    release();
    await waitFor(() => {
      expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    });
    expect(screen.getByTestId('link-action-status')).toHaveTextContent(
      'Link promo disabled.',
    );
    // The default list shows active links: the row is gone, from the server.
    expect(rowOf('promo')).toBeNull();
    expect(rowOf('docs')).not.toBeNull();
    // Its opener left the page with it: focus moved to the announcement.
    expect(screen.getByTestId('link-action-status')).toHaveFocus();

    expect(mockUrlPairs.patches).toEqual([
      { slug: 'promo', body: { enabled: false }, status: 200 },
    ]);
    const [sent] = mockBackend.requestsTo('PATCH', PROMO);
    expect(patchRequests()).toHaveLength(1);
    expect(sent?.headers.get('X-CSRF-Token')).toBe(mockBackend.csrf);
    expect(sent?.headers.get('Content-Type')).toBe('application/json');
    expect(mockBackend.requestsTo('GET', LIST).length).toBeGreaterThan(
      listsBefore,
    );
  });

  const failures: [string, () => void, RegExp][] = [
    [
      '403 (the server refuses the role)',
      () => {
        server.use(
          http.patch(apiPath('/url-pairs/:slug'), () =>
            apiErrorResponse(403, 'not_authorized', 'permission denied'),
          ),
        );
      },
      /Not allowed.*Your role does not permit this\..*not_authorized.*req_test_\d+/s,
    ],
    [
      '429 (mutation budget)',
      () => {
        mockBackend.rateLimitMutations(1);
      },
      new RegExp(
        `Try again in ${String(MOCK_MUTATION_RETRY_AFTER_SECONDS)} s\\..*rate_limited.*req_test_\\d+`,
        's',
      ),
    ],
    [
      '400 (refused request)',
      () => {
        server.use(
          http.patch(apiPath('/url-pairs/:slug'), () =>
            apiErrorResponse(400, 'invalid_request', 'unknown field: x'),
          ),
        );
      },
      /Invalid request.*unknown field: x.*invalid_request.*Request ID: req_test_\d+/s,
    ],
    [
      'a network error',
      () => {
        server.use(
          http.patch(apiPath('/url-pairs/:slug'), () => HttpResponse.error()),
        );
      },
      /Server unreachable.*The server could not be reached\..*network_error/s,
    ],
  ];

  it.each(failures)(
    'leaves the link as it was on %s and reports it',
    async (_name, arrange, message) => {
      await openList();
      await userEvent.click(
        screen.getByRole('button', { name: 'Disable promo' }),
      );
      arrange();
      const dialog = screen.getByRole('dialog');
      await userEvent.click(
        within(dialog).getByRole('button', { name: 'Disable link' }),
      );

      const alert = await within(dialog).findByRole('alert');
      expect(alert).toHaveTextContent(/Disabling link promo failed/);
      expect(alert).toHaveTextContent(message);
      // Still open, still active, nothing announced; the button works again.
      expect(within(rowOf('promo') as HTMLElement).getByText('active')).toBeInTheDocument();
      expect(screen.getByTestId('link-action-status')).toHaveTextContent('');
      expect(
        within(dialog).getByRole('button', { name: 'Disable link' }),
      ).toHaveAttribute('aria-disabled', 'false');
      expect(mockUrlPairs.all.find((pair) => pair.slug === 'promo')?.status).toBe(
        'active',
      );
    },
  );
});

describe('URL pairs: enable', () => {
  it('enables in one action with {"enabled":true} and shows the server state', async () => {
    await openList('/admin/url-pairs?status=disabled');
    expect(rowOf('old-link')).not.toBeNull();
    const release = mockUrlPairs.holdPatches();

    const button = screen.getByRole('button', { name: 'Enable old-link' });
    await userEvent.dblClick(button);
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    await waitFor(() => {
      expect(
        screen.getByRole('button', { name: 'Enabling… old-link' }),
      ).toHaveAttribute('aria-disabled', 'true');
    });
    expect(
      within(rowOf('old-link') as HTMLElement).getByText('disabled'),
    ).toBeInTheDocument();

    release();
    expect(await screen.findByText('Link old-link enabled.')).toBeInTheDocument();
    await waitFor(() => {
      expect(rowOf('old-link')).toBeNull();
    });
    expect(mockUrlPairs.patches).toEqual([
      { slug: 'old-link', body: { enabled: true }, status: 200 },
    ]);
    expect(patchRequests()).toHaveLength(1);
  });

  it('reports a failed enable with a retry that repeats the request', async () => {
    await openList('/admin/url-pairs?status=disabled');
    mockBackend.rateLimitMutations(1);
    await userEvent.click(
      screen.getByRole('button', { name: 'Enable old-link' }),
    );

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Enabling link old-link failed');
    expect(alert).toHaveTextContent(
      `Try again in ${String(MOCK_MUTATION_RETRY_AFTER_SECONDS)} s.`,
    );
    expect(
      within(rowOf('old-link') as HTMLElement).getByText('disabled'),
    ).toBeInTheDocument();

    await userEvent.click(within(alert).getByRole('button', { name: 'Try again' }));
    expect(await screen.findByText('Link old-link enabled.')).toBeInTheDocument();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(patchRequests()).toHaveLength(2);
  });
});

describe('URL pairs: mutation budget', () => {
  it('a rate-limited mutation leaves reads working, and the wait is the mutation budget\'s', async () => {
    await openList();
    const listsBefore = mockBackend.requestsTo('GET', LIST).length;
    // Every mutation is refused; the read budget is untouched.
    mockBackend.rateLimitMutations();
    await userEvent.click(screen.getByRole('button', { name: 'Disable promo' }));
    const dialog = await screen.findByRole('dialog');
    await userEvent.click(
      within(dialog).getByRole('button', { name: 'Disable link' }),
    );

    const alert = await within(dialog).findByRole('alert');
    expect(alert).toHaveTextContent('Disabling link promo failed');
    expect(alert).toHaveTextContent(
      `Try again in ${String(MOCK_MUTATION_RETRY_AFTER_SECONDS)} s.`,
    );
    expect(mockUrlPairs.patches).toEqual([
      { slug: 'promo', body: { enabled: false }, status: 429 },
    ]);
    // Nothing was refetched for a refused mutation, and nothing changed.
    expect(mockBackend.requestsTo('GET', LIST)).toHaveLength(listsBefore);
    expect(
      within(rowOf('promo') as HTMLElement).getByText('active'),
    ).toBeInTheDocument();

    // Reads still answer: sorting the list sends a request that succeeds.
    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    await userEvent.click(
      within(screen.getByRole('table', { name: 'URL pairs' })).getByRole(
        'button',
        { name: /Short code/ },
      ),
    );
    await waitFor(() => {
      expect(mockBackend.requestsTo('GET', LIST).length).toBeGreaterThan(
        listsBefore,
      );
    });
    await waitFor(() => {
      expect(
        Array.from(
          screen
            .getByRole('table', { name: 'URL pairs' })
            .querySelectorAll('tbody tr > td:first-child'),
          (cell) => cell.textContent,
        ),
      ).toEqual(['promo', 'docs']);
    });
    expect(screen.queryByText('Too many requests')).not.toBeInTheDocument();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });

  it('a spent read budget does not refuse a mutation', async () => {
    await openList();
    mockBackend.rateLimitReads();
    await userEvent.click(screen.getByRole('button', { name: 'Disable promo' }));
    const dialog = await screen.findByRole('dialog');
    await userEvent.click(
      within(dialog).getByRole('button', { name: 'Disable link' }),
    );
    await waitFor(() => {
      expect(mockUrlPairs.patches).toEqual([
        { slug: 'promo', body: { enabled: false }, status: 200 },
      ]);
    });
    mockBackend.rateLimitReads(0);
  });
});

describe('URL pairs: read-only user', () => {
  it('sees the list and its links but no mutation control', async () => {
    await openList('/admin/url-pairs', 'read-only');
    expect(rowOf('promo')).not.toBeNull();
    expect(
      screen.getByRole('link', { name: 'Analytics for promo' }),
    ).toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: /^(Disable|Enable|Edit)/ }),
    ).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: /Delete/i })).not.toBeInTheDocument();
  });
});

describe('URL pairs: logout', () => {
  it('purges the link and analytics caches', async () => {
    seed();
    const { router } = renderApp('/admin/url-pairs/promo');
    await screen.findByRole('group', { name: 'Link metrics' });
    const summary = `${API}/analytics/links/promo`;
    expect(mockBackend.requestsTo('GET', PROMO)).toHaveLength(1);
    expect(mockBackend.requestsTo('GET', summary)).toHaveLength(1);

    await userEvent.click(screen.getByRole('button', { name: 'Log out' }));
    await userEvent.type(await screen.findByLabelText('Username'), 'alice');
    await userEvent.type(screen.getByLabelText('Password'), MOCK_PASSPHRASE);
    await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));
    await screen.findByRole('heading', { level: 1, name: 'Dashboard' });

    // Well inside the 30 s freshness window: only a purged cache refetches.
    await router.navigate({ to: '/url-pairs/$slug', params: { slug: 'promo' } });
    await screen.findByRole('group', { name: 'Link metrics' });
    expect(mockBackend.requestsTo('GET', PROMO)).toHaveLength(2);
    expect(mockBackend.requestsTo('GET', summary)).toHaveLength(2);
  });
});
