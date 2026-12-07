import type { QueryClient } from '@tanstack/react-query';
import { createMemoryHistory } from '@tanstack/react-router';
import { render, type RenderResult } from '@testing-library/react';

import { App } from '../app/App';
import { createAppRouter, type AppRouter } from '../app/router';
import {
  ADMIN_IDENTITY,
  mockBackend,
  READ_ONLY_IDENTITY,
  type MockIdentity,
} from './msw/mockBackend';

/** Who the mocked backend considers signed in when the app starts. */
export type RenderAs = 'admin' | 'read-only' | 'anonymous' | MockIdentity;

export interface RenderAppOptions {
  /**
   * Session the mocked `GET /auth/me` reports at startup. Defaults to
   * `'admin'` so page/layout tests land inside the chrome; pass
   * `'anonymous'` to start signed out.
   */
  as?: RenderAs;
  /** Query client to run the app on, for tests that inspect the cache. */
  queryClient?: QueryClient;
}

/**
 * Renders the whole application on an in-memory history against the MSW
 * mock backend.
 *
 * @param path Initial URL including the `/admin` basepath, e.g.
 *   `/admin/dashboard`.
 * @param options See {@link RenderAppOptions}.
 * @returns The Testing Library result plus the router instance. The session
 *   check and route matching are asynchronous: use `findBy*` queries for the
 *   first assertion.
 */
export function renderApp(
  path: string,
  options: RenderAppOptions = {},
): RenderResult & { router: AppRouter } {
  const as = options.as ?? 'admin';
  if (as === 'admin') {
    mockBackend.signIn(ADMIN_IDENTITY);
  } else if (as === 'read-only') {
    mockBackend.signIn(READ_ONLY_IDENTITY);
  } else if (as !== 'anonymous') {
    mockBackend.signIn(as);
  }

  const router = createAppRouter(
    createMemoryHistory({ initialEntries: [path] }),
  );
  const result = render(
    <App router={router} queryClient={options.queryClient} />,
  );
  return { ...result, router };
}
