import type { QueryClient } from '@tanstack/react-query';
import {
  createMemoryHistory,
  createRootRoute,
  createRoute,
  createRouter,
  Outlet,
  RouterProvider,
} from '@tanstack/react-router';
import { act, render, waitFor } from '@testing-library/react';

import { AppProviders, createQueryClient } from '../app/providers';
import { SEARCH_SERIALIZATION } from '../model/searchParams';
import { mockBackend, type MockIdentity } from './msw/mockBackend';

export interface RenderHookInRouterOptions {
  /**
   * Initial URL (no basepath), e.g. `/list?page=2`. The test router has two
   * routes rendering the hook: `/list` and `/other`. Defaults to `/list`.
   */
  path?: string;
  /** Sign this identity in before rendering (for hooks that fetch). */
  as?: MockIdentity;
}

export interface HookInRouter<T> {
  /** Latest value returned by the hook. */
  result: { current: T };
  /** How many times the hook's component rendered. */
  renders: () => number;
  /** Current search string, including the leading `?` (or empty). */
  search: () => string;
  /** Current search params. */
  params: () => URLSearchParams;
  /** Current pathname (no basepath), e.g. `/list`. */
  pathname: () => string;
  /** Number of entries in the memory history. */
  historyLength: () => number;
  /**
   * The history actions since the render, oldest first (`PUSH`,
   * `REPLACE`, `BACK`, ...): what navigated, and how.
   */
  historyActions: () => string[];
  /** Navigates like a typed URL / followed link and waits for it. */
  go: (href: string) => Promise<void>;
  /** History Back, awaited. */
  back: () => Promise<void>;
  /** The query client of this render. */
  queryClient: QueryClient;
  /** Unmounts the tree. */
  unmount: () => void;
}

/**
 * Renders a hook inside a real router (memory history) and the application
 * providers (query cache + auth), against the MSW mock backend.
 *
 * @typeParam T The hook's return type.
 * @param useHook The hook under test.
 * @param options See {@link RenderHookInRouterOptions}.
 * @returns Accessors for the hook value and the URL, once the first route
 *   has rendered.
 */
export async function renderHookInRouter<T>(
  useHook: () => T,
  options: RenderHookInRouterOptions = {},
): Promise<HookInRouter<T>> {
  if (options.as !== undefined) {
    mockBackend.signIn(options.as);
  }
  const result = { current: undefined as T };
  let renderCount = 0;

  function Probe() {
    const value = useHook();
    // Test harness: publish the latest hook value to the test body.
    result.current = value;
    renderCount += 1;
    return <span data-testid="probe" />;
  }

  const rootRoute = createRootRoute({ component: Outlet });
  const routeTree = rootRoute.addChildren([
    createRoute({
      getParentRoute: () => rootRoute,
      path: '/list',
      component: Probe,
    }),
    createRoute({
      getParentRoute: () => rootRoute,
      path: '/other',
      component: Probe,
    }),
  ]);
  const history = createMemoryHistory({
    initialEntries: [options.path ?? '/list'],
  });
  const historyActions: string[] = [];
  history.subscribe(({ action }) => {
    historyActions.push(action.type);
  });
  const router = createRouter({
    routeTree,
    history,
    ...SEARCH_SERIALIZATION,
    defaultPreload: false,
  });
  const queryClient = createQueryClient();

  const view = render(
    <AppProviders queryClient={queryClient}>
      {/* The app registers its own router type; this is a test router. */}
      <RouterProvider router={router as never} />
    </AppProviders>,
  );
  await view.findByTestId('probe');

  const settle = async (pathAndSearch: string) => {
    await waitFor(() => {
      const location = router.state.location;
      if (`${location.pathname}${location.searchStr}` !== pathAndSearch) {
        throw new Error('navigation pending');
      }
    });
  };

  return {
    result,
    renders: () => renderCount,
    search: () => router.history.location.search,
    params: () => new URLSearchParams(router.history.location.search),
    pathname: () => router.history.location.pathname,
    historyLength: () => router.history.length,
    historyActions: () => [...historyActions],
    go: async (href: string) => {
      await act(async () => {
        router.history.push(href);
        await router.load();
      });
    },
    back: async () => {
      await act(async () => {
        router.history.back();
        await Promise.resolve();
      });
      await settle(
        `${router.history.location.pathname}${router.history.location.search}`,
      );
    },
    queryClient,
    unmount: view.unmount,
  };
}
