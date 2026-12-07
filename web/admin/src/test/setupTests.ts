import '@testing-library/jest-dom/vitest';

import { cleanup, configure } from '@testing-library/react';
import { afterAll, afterEach, beforeAll, vi } from 'vitest';

import { resetApiClient } from '../api/apiClient';
import { clearSignOutNotice } from '../auth/signOutNotice';
import { mockAuditLog } from './msw/auditLog';
import { mockConsoleUsers } from './msw/consoleUsers';
import { mockExports, mockSettings } from './msw/exports';
import { FakeResizeObserver, fakeCharts } from './fakeECharts';
import { restoreRealTime } from './fakeTime';
import { mockAnalytics } from './msw/analyticsOverview';
import { mockIdentity } from './msw/identity';
import { mockLinkAnalytics } from './msw/linkAnalytics';
import { mockBackend } from './msw/mockBackend';
import { mockUrlPairs } from './msw/urlPairs';
import { server } from './msw/server';

// The first render in a file pays for module loading and router start-up, and
// the suite runs alongside C++ builds on shared machines. Give async queries
// (`findBy*`, `waitFor`) more headroom than Testing Library's 1 s default so a
// slow first paint is not reported as a failure.
configure({ asyncUtilTimeout: 5000 });

// jsdom does not implement window.scrollTo, which TanStack Router calls on
// navigation (scroll reset); stub it to keep test output clean.
vi.stubGlobal('scrollTo', vi.fn());

// jsdom has no canvas, so the chart library is replaced at its one module
// boundary by recording fakes (see ./fakeECharts.ts); the real
// `EChartsCanvas` and everything above it run unchanged.
vi.mock('../components/charts/echartsCore', async () => {
  const fake = await import('./fakeECharts');
  return { initChart: fake.initChart };
});

// jsdom has no ResizeObserver; this one fires on `fakeCharts.resize()`.
vi.stubGlobal('ResizeObserver', FakeResizeObserver);

// All HTTP goes through MSW; an unhandled request is a test failure.
beforeAll(() => {
  server.listen({ onUnhandledFrame: 'error' });
});

// Vitest globals are disabled, so Testing Library's automatic cleanup is not
// registered; unmount rendered trees explicitly after every test. Then drop
// per-test handlers, the mock session, and the client's in-memory CSRF token.
afterEach(() => {
  // A test may have faked the clock (./fakeTime.ts); give it back first so
  // unmounting and the resets below run on real time.
  restoreRealTime();
  cleanup();
  server.resetHandlers();
  mockBackend.reset();
  mockUrlPairs.reset();
  mockAnalytics.reset();
  mockLinkAnalytics.reset();
  mockConsoleUsers.reset();
  mockAuditLog.reset();
  mockIdentity.reset();
  mockExports.reset();
  mockSettings.reset();
  fakeCharts.reset();
  resetApiClient();
  clearSignOutNotice();
});

afterAll(() => {
  server.close();
});
