import {
  createMemoryHistory,
  createRootRoute,
  createRoute,
  createRouter,
  Outlet,
  RouterProvider,
} from '@tanstack/react-router';
import { render, type RenderResult } from '@testing-library/react';
import type { ComponentType } from 'react';

import { AppProviders, createQueryClient } from '../app/providers';
import { SEARCH_SERIALIZATION } from '../model/searchParams';
import { mockBackend, type MockIdentity } from './msw/mockBackend';

/** Options of {@link renderInRouter}. */
export interface RenderInRouterOptions {
  /** Initial location. Defaults to `/list`. */
  path?: string;
  /** Signs this identity in first, for components that read the session. */
  as?: MockIdentity;
}

/** A component mounted in a throw-away router. */
export interface ComponentInRouter extends RenderResult {
  /** Current search string, e.g. `?status=disabled`. */
  search: () => string;
  /** Current search params. */
  params: () => URLSearchParams;
  /** Browser Back: returns to the previous history entry. */
  back: () => void;
  /** Browser Forward: re-enters the entry Back left. */
  forward: () => void;
}

/**
 * Mounts a component that uses URL-backed state (`useFilters`,
 * `useDateRange`, ...) without the application shell: a one-route router
 * (`/list`) inside the real providers. The component counterpart of
 * `renderHookInRouter`.
 *
 * @param Component The component to mount; it takes no props (close over
 *   them in a small wrapper).
 * @param options See {@link RenderInRouterOptions}.
 * @returns Testing Library's result plus URL readers, once mounted.
 */
export async function renderInRouter(
  Component: ComponentType,
  options: RenderInRouterOptions = {},
): Promise<ComponentInRouter> {
  if (options.as !== undefined) {
    mockBackend.signIn(options.as);
  }

  function Page() {
    return (
      <div data-testid="route-root">
        <Component />
      </div>
    );
  }

  const rootRoute = createRootRoute({ component: Outlet });
  const routeTree = rootRoute.addChildren([
    createRoute({
      getParentRoute: () => rootRoute,
      path: '/list',
      component: Page,
    }),
  ]);
  const router = createRouter({
    routeTree,
    history: createMemoryHistory({
      initialEntries: [options.path ?? '/list'],
    }),
    ...SEARCH_SERIALIZATION,
    defaultPreload: false,
  });

  const view = render(
    <AppProviders queryClient={createQueryClient()}>
      {/* The app registers its own router type; this is a test router. */}
      <RouterProvider router={router as never} />
    </AppProviders>,
  );
  await view.findByTestId('route-root');

  return {
    ...view,
    search: () => router.history.location.search,
    params: () => new URLSearchParams(router.history.location.search),
    back: () => {
      router.history.back();
    },
    forward: () => {
      router.history.forward();
    },
  };
}
