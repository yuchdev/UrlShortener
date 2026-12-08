import { setupServer } from 'msw/node';

import { handlers } from './handlers';

/**
 * MSW server used by the Vitest run (started in `setupTests.ts`). Requests
 * without a handler fail the test, so no test can silently reach a network.
 */
export const server = setupServer(...handlers);
