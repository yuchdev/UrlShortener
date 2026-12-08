import type { QueryClient } from '@tanstack/react-query';
import { RouterProvider } from '@tanstack/react-router';
import { useState } from 'react';

import { AppProviders } from './providers';
import { createAppRouter, type AppRouter } from './router';

interface AppProps {
  /** Optional router override (tests inject a memory-history router). */
  router?: AppRouter;
  /** Optional query-client override (tests inspect the cache). */
  queryClient?: QueryClient;
}

/** Application root: provider tree around the routed page tree. */
export function App({ router, queryClient }: AppProps) {
  const [activeRouter] = useState(() => router ?? createAppRouter());
  return (
    <AppProviders queryClient={queryClient}>
      <RouterProvider router={activeRouter} />
    </AppProviders>
  );
}
