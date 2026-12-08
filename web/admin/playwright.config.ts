import { defineConfig, devices } from '@playwright/test';

// End-to-end tests of the admin console against the REAL backend binary
// (`cmake-build/url_shortener`). `e2e/global-setup.ts` seeds a throwaway
// admin store, launches the binary on a free loopback port and tears it all
// down afterwards. A second instance with the public listener enabled backs
// the analytics specs (real redirects -> click events); it is started with
// `--http-bind-address 127.0.0.1`, so a run binds loopback ports only.
//
// A third instance exists only for `zz-login-throttle.spec.ts`, which spends
// a login budget on purpose; a fourth only for the contract test that spends
// the identity read budget; a fifth, the only one with visitor tracking
// enabled, backs `identity-populated.spec.ts`; a sixth, with its own links
// and click events, backs `exports.spec.ts`.
//
// One worker, files in alphabetical order: the specs share the servers and
// what they leave behind there (users, audit rows, link statistics).
export default defineConfig({
  testDir: './e2e',
  testMatch: '**/*.spec.ts',
  outputDir: './test-results',
  globalSetup: './e2e/global-setup.ts',
  fullyParallel: false,
  workers: 1,
  retries: 0,
  forbidOnly: process.env.CI !== undefined,
  timeout: 30_000,
  expect: { timeout: 10_000 },
  reporter: [['list']],
  use: {
    headless: true,
    // Traces and videos would record the typed credentials and the session
    // cookie; keep them off. A failure screenshot shows a masked field only.
    trace: 'off',
    video: 'off',
    screenshot: 'only-on-failure',
  },
  projects: [{ name: 'chromium', use: { ...devices['Desktop Chrome'] } }],
});
