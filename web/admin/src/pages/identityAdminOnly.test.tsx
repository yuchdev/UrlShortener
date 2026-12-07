import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import { NAV_ITEMS } from '../app/navigation';
import { createQueryClient } from '../app/providers';
import {
  apiRequests,
  identityRequests,
  navLabels,
  sectionToggle,
} from '../test/identityPages';
import { apiPath } from '../test/msw/handlers';
import { mockIdentity, mockIdentityId } from '../test/msw/identity';
import { mockBackend, READ_ONLY_IDENTITY } from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp } from '../test/renderApp';

vi.setConfig({ testTimeout: 20_000 });

const V1 = mockIdentityId('visitor', 1);
const F1 = mockIdentityId('fingerprint', 1);
const IP1 = mockIdentityId('ip', 1);

const IDENTITY_NAV = ['Visitor Profiles', 'Fingerprints', 'IP Addresses'];

/** Every explorer page: its address and what an Admin sees first. */
const PAGES = [
  ['visitor list', '/admin/visitor-profiles?risk_level=high', '/visitor-profiles'],
  ['visitor detail', `/admin/visitor-profiles/${V1}?open=events,ips`, `/visitor-profiles/${V1}`],
  ['fingerprint list', '/admin/fingerprints?provider=noop', '/fingerprints'],
  ['fingerprint detail', `/admin/fingerprints/${F1}?open=regenerations`, `/fingerprints/${F1}`],
  ['IP list', '/admin/ips?page=2', '/ips'],
  ['IP detail', `/admin/ips/${IP1}?open=visitors`, `/ips/${IP1}`],
] as const;

function scopes(client: ReturnType<typeof createQueryClient>): unknown[] {
  return client
    .getQueryCache()
    .getAll()
    .map((query) => query.queryKey[0]);
}

function refuseEverythingIdentity() {
  const refuse = ({ request }: { request: Request }) => {
    mockBackend.record(request);
    return HttpResponse.json(
      { error: { code: 'not_authorized', message: 'permission denied' } },
      { status: 403 },
    );
  };
  server.use(
    http.get(apiPath('/visitor-profiles'), refuse),
    http.get(apiPath('/visitor-profiles/*'), refuse),
    http.get(apiPath('/fingerprints'), refuse),
    http.get(apiPath('/fingerprints/*'), refuse),
    http.get(apiPath('/ips'), refuse),
    http.get(apiPath('/ips/*'), refuse),
  );
}

describe('identity explorer: navigation', () => {
  it('gates the three items on the admin hint, not on the per-area read hints', () => {
    for (const label of IDENTITY_NAV) {
      expect(NAV_ITEMS.find((item) => item.label === label)?.permission).toBe(
        'console_users:manage',
      );
    }
  });

  it('shows the items to an admin', async () => {
    renderApp('/admin/dashboard');
    await screen.findByRole('navigation', { name: 'Main navigation' });
    expect(navLabels()).toEqual(expect.arrayContaining(IDENTITY_NAV));
  });

  it('hides the items from a read-only user', async () => {
    renderApp('/admin/dashboard', { as: 'read-only' });
    await screen.findByRole('navigation', { name: 'Main navigation' });
    await screen.findByRole('heading', { level: 1 });
    // As on the real listener, the role's `auth.me` has no identity hint.
    for (const hint of ['visitor_profiles:read', 'fingerprints:read', 'ips:read']) {
      expect(READ_ONLY_IDENTITY.permissions).not.toContain(hint);
    }
    for (const label of IDENTITY_NAV) {
      expect(navLabels()).not.toContain(label);
    }
    expect(navLabels()).toContain('URL Pairs');
  });

  it('still hides them from a session that lists the per-area read hints', async () => {
    // An older server listed the three read hints for the read-only role
    // while refusing its requests: the items follow the admin hint alone.
    renderApp('/admin/dashboard', {
      as: {
        ...READ_ONLY_IDENTITY,
        permissions: [
          ...READ_ONLY_IDENTITY.permissions,
          'visitor_profiles:read',
          'fingerprints:read',
          'ips:read',
          'audit_log:read',
        ],
      },
    });
    await screen.findByRole('navigation', { name: 'Main navigation' });
    await screen.findByRole('heading', { level: 1 });
    for (const label of [...IDENTITY_NAV, 'Audit Log', 'Console Users']) {
      expect(navLabels()).not.toContain(label);
    }
  });
});

describe('identity explorer: read-only deep links', () => {
  it.each(PAGES)(
    'the %s renders "Not available" and sends no request at all',
    async (_name, path) => {
      mockIdentity.seedSample();
      renderApp(path, { as: 'read-only' });
      const main = await screen.findByRole('main');
      expect(within(main).getByText('Not available')).toBeInTheDocument();
      expect(
        within(main).getByText(
          'Your role does not include the identity explorer.',
        ),
      ).toBeInTheDocument();
      expect(within(main).queryByRole('heading', { level: 1 })).toBeNull();
      expect(within(main).queryByRole('table')).toBeNull();
      expect(within(main).queryByRole('button')).toBeNull();
      // Give anything that would fire a chance to; then: nothing did.
      await waitFor(() => {
        expect(navLabels()).toContain('Dashboard');
      });
      expect(apiRequests()).toEqual([]);
    },
  );

  it('does not even validate or echo the id of a read-only deep link', async () => {
    renderApp('/admin/ips/203.0.113.7', { as: 'read-only' });
    const main = await screen.findByRole('main');
    expect(within(main).getByText('Not available')).toBeInTheDocument();
    expect(main.textContent).not.toContain('203.0.113');
    expect(apiRequests()).toEqual([]);
  });
});

describe('identity explorer: an admin', () => {
  it.each(PAGES)('opens the %s with its first request', async (_name, path, first) => {
    mockIdentity.seedSample();
    renderApp(path);
    await waitFor(() => {
      expect(identityRequests().length).toBeGreaterThan(0);
    });
    expect(identityRequests()[0]?.split('?')[0]).toBe(first);
    const main = await screen.findByRole('main');
    expect(within(main).queryByText('Not available')).toBeNull();
  });
});

describe('identity explorer: a 403 from the server', () => {
  it.each(PAGES)(
    'on the %s shows "Not permitted", keeps nothing and does not loop',
    async (_name, path) => {
      refuseEverythingIdentity();
      const client = createQueryClient();
      renderApp(path, { queryClient: client });
      expect(await screen.findByText('Not permitted')).toBeInTheDocument();
      expect(screen.getByRole('alert')).toHaveTextContent(
        /does not have admin access to the identity explorer/,
      );
      await waitFor(() => {
        expect(scopes(client)).toEqual(['auth']);
      });
      // The session was re-read; the refused reads were not repeated.
      const sent = identityRequests().length;
      expect(sent).toBeGreaterThan(0);
      expect(sent).toBeLessThanOrEqual(3);
      await waitFor(() => {
        expect(
          mockBackend.requestsTo('GET', '/admin/api/v1/auth/me').length,
        ).toBeGreaterThanOrEqual(2);
      });
      expect(identityRequests()).toHaveLength(sent);
    },
  );

  it('mid-session on a list: purges every cache, re-reads the session, drops the nav', async () => {
    mockIdentity.seedSample();
    const client = createQueryClient();
    renderApp('/admin/visitor-profiles', { queryClient: client });
    await screen.findByRole('table', { name: 'Visitor profiles' });
    expect(scopes(client)).toEqual(
      expect.arrayContaining(['auth', 'visitorProfiles']),
    );

    // Demoted in another session.
    mockBackend.signIn({ ...READ_ONLY_IDENTITY, username: 'alice' });
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));

    expect(await screen.findByText('Not available')).toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Visitor profiles' }),
    ).not.toBeInTheDocument();
    await waitFor(() => {
      expect(navLabels()).not.toContain('Visitor Profiles');
    });
    expect(scopes(client)).toEqual(['auth']);
    expect(identityRequests()).toHaveLength(2);
  });

  it('mid-session on a related section: the whole page and every identity cache go', async () => {
    mockIdentity.seedSample();
    const client = createQueryClient();
    renderApp(`/admin/fingerprints/${F1}?open=ips`, { queryClient: client });
    await screen.findByRole('table', { name: 'IP networks' });
    expect(scopes(client)).toEqual(
      expect.arrayContaining(['auth', 'fingerprints']),
    );

    mockBackend.signIn({ ...READ_ONLY_IDENTITY, username: 'alice' });
    await userEvent.click(sectionToggle('Events'));

    expect(await screen.findByText('Not available')).toBeInTheDocument();
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('region', { name: 'Signals' }),
    ).not.toBeInTheDocument();
    await waitFor(() => {
      expect(scopes(client)).toEqual(['auth']);
    });
  });
});

describe('identity explorer: caches', () => {
  async function browse(client: ReturnType<typeof createQueryClient>) {
    mockIdentity.seedSample();
    renderApp('/admin/visitor-profiles', { queryClient: client });
    await screen.findByRole('table', { name: 'Visitor profiles' });
    await userEvent.click(
      screen.getByRole('link', { name: `Visitor profile ${V1.slice(0, 8)}…` }),
    );
    await screen.findByRole('group', { name: 'Visitor profile metrics' });
    await userEvent.click(sectionToggle('IP networks'));
    await screen.findByRole('table', { name: 'IP networks' });
    await userEvent.click(screen.getByRole('link', { name: 'Fingerprints' }));
    await screen.findByRole('table', { name: 'Fingerprints' });
    await userEvent.click(screen.getByRole('link', { name: 'IP Addresses' }));
    await screen.findByRole('table', { name: 'IP networks' });
    expect(scopes(client)).toEqual(
      expect.arrayContaining(['auth', 'visitorProfiles', 'fingerprints', 'ips']),
    );
  }

  it('holds only ids and declared parameters in its query keys', async () => {
    const client = createQueryClient();
    await browse(client);
    const keys = client
      .getQueryCache()
      .getAll()
      .map((query) => query.queryKey)
      .filter((key) => key[0] !== 'auth');
    expect(keys).toEqual(
      expect.arrayContaining([
        [
          'visitorProfiles',
          'list',
          {
            page: {
              page: 1,
              page_size: 50,
              sort_by: 'last_seen_at',
              sort_direction: 'desc',
            },
            params: {},
          },
        ],
        ['visitorProfiles', 'detail', V1, {}],
        [
          'visitorProfiles',
          'related',
          V1,
          'ips',
          { page: { page: 1, page_size: 25 } },
        ],
      ]),
    );
    // Besides those: the two lists, and the idle entries of the two
    // sections that were never opened (no request, no data).
    expect(keys.map((key) => key.slice(0, -1).join('/')).sort()).toEqual([
      'fingerprints/list',
      'ips/list',
      `visitorProfiles/detail/${V1}`,
      'visitorProfiles/list',
      `visitorProfiles/related/${V1}/events`,
      `visitorProfiles/related/${V1}/fingerprints`,
      `visitorProfiles/related/${V1}/ips`,
    ]);
    for (const key of keys) {
      const params = key.at(-1) as Record<string, Record<string, unknown>>;
      expect(Object.keys(params).every((name) => ['page', 'params'].includes(name))).toBe(true);
      expect(
        Object.keys(params.page ?? {}).every((name) =>
          ['page', 'page_size', 'sort_by', 'sort_direction'].includes(name),
        ),
      ).toBe(true);
      expect(
        Object.keys(params.params ?? {}).every((name) =>
          ['risk_level', 'provider'].includes(name),
        ),
      ).toBe(true);
    }
    expect(
      client
        .getQueryCache()
        .getAll()
        .filter(
          (query) =>
            query.queryKey.includes('related') &&
            !query.queryKey.includes('ips'),
        )
        .map((query) => [query.state.data, query.state.fetchStatus]),
    ).toEqual([
      [undefined, 'idle'],
      [undefined, 'idle'],
    ]);
  });

  it('logout purges every identity cache', async () => {
    const client = createQueryClient();
    await browse(client);
    await userEvent.click(screen.getByRole('button', { name: 'Log out' }));
    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    // The final purge follows the unmount of the page that was open.
    await waitFor(() => {
      expect(scopes(client)).toEqual(['auth']);
    });
    expect(client.getMutationCache().getAll()).toHaveLength(0);
  });

  it('a 401 purges them as well', async () => {
    const client = createQueryClient();
    await browse(client);
    mockBackend.expireSession();
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    // Nothing but the session entry survives. (The purge of the 401 runs
    // while the refused page is still mounted, so that page may register
    // its own, now empty, entry again before it unmounts; `AuthProvider`
    // purges once more after the unmount - an effect, so it is awaited.)
    await waitFor(() => {
      expect(scopes(client)).toEqual(['auth']);
    });
    expect(
      scopes(client).filter(
        (scope) => scope === 'visitorProfiles' || scope === 'fingerprints',
      ),
    ).toEqual([]);
  });
});
