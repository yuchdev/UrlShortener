import { QueryClient, QueryClientProvider } from '@tanstack/react-query';
import { useState, type ReactNode } from 'react';

import { AuthProvider } from '../auth/AuthProvider';

/**
 * Default stale time for server state: 30 seconds.
 *
 * Admin data (analytics aggregates, listings) changes slowly relative to an
 * operator's navigation, so a conservative 30s window avoids refetching on
 * every mount/tab switch while keeping screens reasonably fresh. Individual
 * queries override this where they need to - e.g. the `['auth','me']` session
 * query uses 60s.
 */
export const DEFAULT_STALE_TIME_MS = 30_000;

/** Unused cache entries are garbage-collected after 5 minutes. */
export const DEFAULT_GC_TIME_MS = 5 * 60_000;

/**
 * Builds a QueryClient with the console-wide defaults. Exported so tests can
 * create an isolated client per test.
 */
export function createQueryClient(): QueryClient {
  return new QueryClient({
    defaultOptions: {
      queries: {
        staleTime: DEFAULT_STALE_TIME_MS,
        gcTime: DEFAULT_GC_TIME_MS,
        // One retry only: admin endpoints are same-origin loopback, so a
        // failure is far more likely a 4xx/5xx than a transient network blip.
        retry: 1,
        refetchOnWindowFocus: false,
      },
      mutations: {
        // Mutations are never retried automatically (not idempotent).
        retry: false,
      },
    },
  });
}

interface AppProvidersProps {
  children: ReactNode;
  /** Optional client override (tests). Defaults to one client per mount. */
  queryClient?: QueryClient;
}

/**
 * Application-wide provider tree: the query cache, and inside it the
 * AuthProvider whose session state is the `['auth','me']` query.
 */
export function AppProviders({ children, queryClient }: AppProvidersProps) {
  const [defaultClient] = useState(createQueryClient);
  return (
    <QueryClientProvider client={queryClient ?? defaultClient}>
      <AuthProvider>{children}</AuthProvider>
    </QueryClientProvider>
  );
}
