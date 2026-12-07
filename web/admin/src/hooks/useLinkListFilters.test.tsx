import { act, waitFor } from '@testing-library/react';
import { http } from 'msw';
import { describe, expect, it } from 'vitest';

import { apiPath } from '../test/msw/handlers';
import {
  ADMIN_IDENTITY,
  apiErrorResponse,
  identityResponse,
  mockBackend,
  READ_ONLY_IDENTITY,
  type MockIdentity,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { makeUrlPair, mockUrlPairs } from '../test/msw/urlPairs';
import { renderHookInRouter } from '../test/renderHookInRouter';
import { useLinkAnalyticsList } from './useLinkAnalytics';
import { useUrlPairs } from './useUrlPairs';

/**
 * The role rule of the two link lists (`useLinkListFilters`), through the
 * hooks that request them: `status=all|deleted` is dropped for a read-only
 * viewer - once, with one `replace` - kept for an admin, and never decided
 * before the role is known.
 */

const URL_PAIRS = '/admin/api/v1/url-pairs';
const ANALYTICS_LINKS = '/admin/api/v1/analytics/links';
const AUTH_ME = '/admin/api/v1/auth/me';

function seed(): void {
  mockUrlPairs.seed([
    makeUrlPair(1, { slug: 'live' }),
    makeUrlPair(2, { slug: 'off', status: 'disabled' }),
    makeUrlPair(3, { slug: 'gone', status: 'deleted' }),
  ]);
}

/** The `status` each list request carried (`null` = none), oldest first. */
function requestedStatuses(path = URL_PAIRS): (string | null)[] {
  return mockBackend
    .requestsTo('GET', path)
    .map((request) =>
      new URLSearchParams(request.path.split('?')[1] ?? '').get('status'),
    );
}

/**
 * Lets everything that is ready to happen happen - effects, navigations,
 * mocked responses - without waiting for time to pass.
 */
async function settle(): Promise<void> {
  for (let turn = 0; turn < 20; turn += 1) {
    await act(async () => {
      await new Promise<void>((resolve) => {
        setImmediate(resolve);
      });
    });
  }
}

/** Holds `GET /auth/me` back until `release()` is called. */
function gateSession(): { release: () => void } {
  let release: () => void = () => undefined;
  const gate = new Promise<void>((resolve) => {
    release = resolve;
  });
  server.use(
    http.get(apiPath('/auth/me'), async ({ request }) => {
      mockBackend.record(request);
      await gate;
      const session = mockBackend.session;
      return session === null
        ? apiErrorResponse(401, 'not_authenticated', 'not authenticated')
        : identityResponse(session);
    }),
  );
  return { release };
}

async function renderList(path: string, as: MockIdentity) {
  seed();
  const view = await renderHookInRouter(() => useUrlPairs(), { path, as });
  return view;
}

describe('useLinkListFilters: admin', () => {
  it.each(['deleted', 'all'])(
    'keeps a deep link with status=%s and requests it once, with the filter',
    async (status) => {
      const view = await renderList(`/list?status=${status}`, ADMIN_IDENTITY);
      await waitFor(() => {
        expect(view.result.current.query.isSuccess).toBe(true);
      });
      await settle();

      expect(requestedStatuses()).toEqual([status]);
      expect(view.result.current.filters.filters.status).toBe(status);
      expect(view.result.current.statusOptions).toContain(status);
      // The URL is as it was, and nothing navigated.
      expect(view.search()).toBe(`?status=${status}`);
      expect(view.historyActions()).toEqual([]);
      expect(view.historyLength()).toBe(1);
    },
  );

  it('shows the deleted links the deep link asked for', async () => {
    const view = await renderList('/list?status=deleted', ADMIN_IDENTITY);
    await waitFor(() => {
      expect(
        view.result.current.query.data?.items.map((item) => item.slug),
      ).toEqual(['gone']);
    });
  });
});

describe('useLinkListFilters: read-only', () => {
  it.each(['deleted', 'all'])(
    'drops a deep link with status=%s once: one request without it, URL cleaned by one replace',
    async (status) => {
      const view = await renderList(
        `/list?status=${status}&tag=odd`,
        READ_ONLY_IDENTITY,
      );
      await waitFor(() => {
        expect(view.result.current.query.isSuccess).toBe(true);
      });
      await waitFor(() => {
        expect(view.params().has('status')).toBe(false);
      });
      await settle();

      // Exactly one request, and it never carried the refused value (so
      // there was no 403 to recover from).
      expect(requestedStatuses()).toEqual([null]);
      expect(view.result.current.query.error).toBeNull();
      expect(view.result.current.filters.filters).toEqual({ tag: 'odd' });
      expect(view.result.current.statusOptions).not.toContain(status);
      // The other filter is untouched; one replace, no new history entry.
      expect(view.search()).toBe('?tag=odd');
      expect(view.historyActions()).toEqual(['REPLACE']);
      expect(view.historyLength()).toBe(1);
    },
  );

  it('does not loop: after the one replace nothing renders or navigates again', async () => {
    const view = await renderList('/list?status=deleted', READ_ONLY_IDENTITY);
    await waitFor(() => {
      expect(view.result.current.query.isSuccess).toBe(true);
      expect(view.search()).toBe('');
    });
    await settle();
    const renders = view.renders();
    const actions = view.historyActions();

    await settle();
    expect(view.renders()).toBe(renders);
    expect(view.historyActions()).toEqual(actions);
    expect(actions).toEqual(['REPLACE']);
    expect(requestedStatuses()).toEqual([null]);
  });

  it('cleans the URL with replace, so Back leaves instead of bouncing', async () => {
    const view = await renderList('/other?tag=odd', READ_ONLY_IDENTITY);
    await waitFor(() => {
      expect(view.result.current.query.isSuccess).toBe(true);
    });
    await view.go('/list?status=deleted');
    await waitFor(() => {
      expect(view.search()).toBe('');
    });
    await settle();
    expect(view.pathname()).toBe('/list');
    // Pushed by the navigation itself; the cleaning added no entry.
    expect(view.historyActions()).toEqual(['PUSH', 'REPLACE']);
    expect(view.historyLength()).toBe(2);

    await view.back();
    await settle();
    // Back is where the operator came from - not the refused URL, which
    // would be cleaned again and trap them on this page.
    expect(view.pathname()).toBe('/other');
    expect(view.search()).toBe('?tag=odd');
    expect(view.historyActions()).toEqual(['PUSH', 'REPLACE', 'BACK']);
    expect(requestedStatuses().filter((status) => status !== null)).toEqual(
      [],
    );
  });

  it('drops a refused value again when it comes back later', async () => {
    const view = await renderList('/list?status=deleted', READ_ONLY_IDENTITY);
    await waitFor(() => {
      expect(view.search()).toBe('');
    });
    await view.go('/list?status=all');
    await waitFor(() => {
      expect(view.search()).toBe('');
    });
    await view.go('/list?status=deleted');
    await waitFor(() => {
      expect(view.search()).toBe('');
    });
    await settle();
    expect(view.historyActions()).toEqual([
      'REPLACE',
      'PUSH',
      'REPLACE',
      'PUSH',
      'REPLACE',
    ]);
    expect(requestedStatuses().filter((status) => status !== null)).toEqual(
      [],
    );
  });

  it.each(['disabled', 'expired'])(
    'keeps status=%s, which the role may request, and rewrites nothing',
    async (status) => {
      const view = await renderList(
        `/list?status=${status}`,
        READ_ONLY_IDENTITY,
      );
      await waitFor(() => {
        expect(view.result.current.query.isSuccess).toBe(true);
      });
      await settle();
      expect(requestedStatuses()).toEqual([status]);
      expect(view.search()).toBe(`?status=${status}`);
      expect(view.historyActions()).toEqual([]);
    },
  );

  it('rewrites nothing when there is no status in the URL', async () => {
    const view = await renderList('/list?tag=odd&page=2', READ_ONLY_IDENTITY);
    await waitFor(() => {
      expect(view.result.current.query.isSuccess).toBe(true);
    });
    await settle();
    expect(view.search()).toBe('?tag=odd&page=2');
    expect(view.historyActions()).toEqual([]);
    expect(requestedStatuses()).toEqual([null]);
  });
});

describe('useLinkListFilters: while the session is still loading', () => {
  it.each([
    ['admin', ADMIN_IDENTITY],
    ['read-only', READ_ONLY_IDENTITY],
  ])(
    'requests nothing and leaves the URL alone until the role (%s) is known',
    async (_role, identity) => {
      const session = gateSession();
      const view = await renderList('/list?status=deleted', identity);
      await waitFor(() => {
        expect(mockBackend.requestsTo('GET', AUTH_ME)).toHaveLength(1);
      });
      await settle();

      expect(view.result.current.query.isPending).toBe(true);
      expect(requestedStatuses()).toEqual([]);
      expect(view.result.current.query.fetchStatus).toBe('idle');
      // Not dropped on a guess: the filter is still in the URL.
      expect(view.search()).toBe('?status=deleted');
      expect(view.historyActions()).toEqual([]);

      session.release();
      await waitFor(() => {
        expect(view.result.current.query.isSuccess).toBe(true);
      });
      await settle();
      expect(requestedStatuses()).toHaveLength(1);
    },
  );

  it('applies the filter once the role arrives as admin', async () => {
    const session = gateSession();
    const view = await renderList('/list?status=deleted', ADMIN_IDENTITY);
    await waitFor(() => {
      expect(mockBackend.requestsTo('GET', AUTH_ME)).toHaveLength(1);
    });
    await settle();
    expect(requestedStatuses()).toEqual([]);

    session.release();
    await waitFor(() => {
      expect(view.result.current.query.isSuccess).toBe(true);
    });
    await settle();
    // One request, with the filter; the URL never changed.
    expect(requestedStatuses()).toEqual(['deleted']);
    expect(
      view.result.current.query.data?.items.map((item) => item.slug),
    ).toEqual(['gone']);
    expect(view.search()).toBe('?status=deleted');
    expect(view.historyActions()).toEqual([]);
  });

  it('drops the filter once the role arrives as read-only: one request, one replace', async () => {
    const session = gateSession();
    const view = await renderList('/list?status=deleted', READ_ONLY_IDENTITY);
    await waitFor(() => {
      expect(mockBackend.requestsTo('GET', AUTH_ME)).toHaveLength(1);
    });
    await settle();
    expect(requestedStatuses()).toEqual([]);

    session.release();
    await waitFor(() => {
      expect(view.result.current.query.isSuccess).toBe(true);
      expect(view.search()).toBe('');
    });
    await settle();
    expect(requestedStatuses()).toEqual([null]);
    expect(view.historyActions()).toEqual(['REPLACE']);
    expect(view.historyLength()).toBe(1);
  });

  it('requests nothing for a visitor who turns out not to be signed in', async () => {
    seed();
    const view = await renderHookInRouter(() => useUrlPairs(), {
      path: '/list?status=deleted',
    });
    await waitFor(() => {
      expect(mockBackend.requestsTo('GET', AUTH_ME)).toHaveLength(1);
    });
    await settle();
    expect(view.result.current.query.fetchStatus).toBe('idle');
    expect(requestedStatuses()).toEqual([]);
    expect(view.search()).toBe('?status=deleted');
    expect(view.historyActions()).toEqual([]);
  });
});

describe('useLinkListFilters: the link-analytics list follows the same rule', () => {
  it('admin: status=deleted kept and requested once', async () => {
    seed();
    const view = await renderHookInRouter(() => useLinkAnalyticsList(), {
      path: '/list?status=deleted',
      as: ADMIN_IDENTITY,
    });
    await waitFor(() => {
      expect(view.result.current.query.isSuccess).toBe(true);
    });
    await settle();
    expect(requestedStatuses(ANALYTICS_LINKS)).toEqual(['deleted']);
    expect(view.params().get('status')).toBe('deleted');
    expect(view.historyActions()).toEqual([]);
  });

  it('read-only: status=deleted dropped once, one request without it', async () => {
    seed();
    const view = await renderHookInRouter(() => useLinkAnalyticsList(), {
      path: '/list?status=deleted',
      as: READ_ONLY_IDENTITY,
    });
    await waitFor(() => {
      expect(view.result.current.query.isSuccess).toBe(true);
      expect(view.params().has('status')).toBe(false);
    });
    await settle();
    expect(requestedStatuses(ANALYTICS_LINKS)).toEqual([null]);
    expect(view.historyActions()).toEqual(['REPLACE']);
  });

  it('requests nothing while the session is still loading', async () => {
    const session = gateSession();
    seed();
    const view = await renderHookInRouter(() => useLinkAnalyticsList(), {
      path: '/list?status=deleted',
      as: ADMIN_IDENTITY,
    });
    await waitFor(() => {
      expect(mockBackend.requestsTo('GET', AUTH_ME)).toHaveLength(1);
    });
    await settle();
    expect(requestedStatuses(ANALYTICS_LINKS)).toEqual([]);

    session.release();
    await waitFor(() => {
      expect(view.result.current.query.isSuccess).toBe(true);
    });
    await settle();
    expect(requestedStatuses(ANALYTICS_LINKS)).toEqual(['deleted']);
  });
});
