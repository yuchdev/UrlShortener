import { test as base, expect, type Page } from '@playwright/test';

import {
  analyticsUrl,
  API,
  appUrl,
  backend,
  backendUnavailable,
  exportsUrl,
  trackingUrl,
} from './env';

/**
 * Shared Playwright fixtures for the admin console e2e suite.
 *
 * Every test automatically gets the {@link PageProblems} watcher: it records
 * console errors, uncaught exceptions, CSP violations and failed HTTP
 * responses of the test's page and fails the test afterwards if anything
 * unexpected was seen. A spec therefore asserts "zero CSP violations and
 * zero console errors" simply by passing.
 */

/** What the watcher saw on the page during one test. */
export interface PageProblems {
  /** `console.error` output and browser-reported errors, minus the noise. */
  consoleErrors: string[];
  /** Uncaught exceptions. */
  pageErrors: string[];
  /** `securitypolicyviolation` events, as `directive <- blocked-uri`. */
  cspViolations: string[];
  /** Responses with status >= 400 that are not an expected auth answer. */
  failedResponses: string[];
  /**
   * Set to `true` by a test that provokes problems on purpose and asserts
   * on them itself; the automatic "nothing went wrong" check is skipped.
   */
  inspectedByTest: boolean;
  /**
   * Failed responses a negative test announced with {@link
   * PageProblems.expectFailure}, as `status METHOD /path`. They are not
   * problems - but each one must actually be seen, or the test fails.
   */
  expectedFailures: string[];
  /** The announced failures that were seen. */
  seenExpectedFailures: string[];
  /**
   * Announces a failed response the test provokes on purpose, BEFORE
   * provoking it: that answer (and the console line Chromium prints for
   * it) is then not a problem, everything else still is, and the test
   * fails if the announced answer never comes.
   *
   * @param status The expected HTTP status (>= 400).
   * @param method The request method.
   * @param path The request path, without query string.
   */
  expectFailure: (status: number, method: string, path: string) => void;
}

/**
 * An auth endpoint answering `401` (no session / rejected credentials) or
 * `429` (throttled) is the contract working, not a fault.
 */
function isExpectedAuthAnswer(status: number, url: string): boolean {
  const path = new URL(url).pathname;
  return (status === 401 || status === 429) && path.startsWith(`${API}/auth/`);
}

const CSP_REPORTER = '__adminE2eReportCspViolation';

async function watch(page: Page, problems: PageProblems): Promise<void> {
  page.on('console', (message) => {
    if (message.type() !== 'error') {
      return;
    }
    // Chromium echoes every non-2xx response as a console error. Expected
    // auth answers are dropped here; anything else is also caught (with its
    // status) by the response listener below.
    const text = message.text();
    const source = message.location().url;
    const status = /status of (\d{3})/.exec(text);
    if (
      text.startsWith('Failed to load resource') &&
      status !== null &&
      source !== '' &&
      (isExpectedAuthAnswer(Number(status[1]), source) ||
        // The echo of an announced failure (the console line names no
        // method, so status and path decide).
        problems.expectedFailures.some((expected) => {
          const [code, , path] = expected.split(' ');
          return code === status[1] && path === new URL(source).pathname;
        }))
    ) {
      return;
    }
    problems.consoleErrors.push(text);
  });
  page.on('pageerror', (error) => {
    problems.pageErrors.push(error.message);
  });
  page.on('response', (response) => {
    const status = response.status();
    if (status >= 400 && !isExpectedAuthAnswer(status, response.url())) {
      const { pathname } = new URL(response.url());
      const failure = `${String(status)} ${response.request().method()} ${pathname}`;
      if (problems.expectedFailures.includes(failure)) {
        problems.seenExpectedFailures.push(failure);
      } else {
        problems.failedResponses.push(failure);
      }
    }
  });

  // Installed through the DevTools protocol, so the page's own CSP does not
  // apply to this listener.
  await page.exposeFunction(CSP_REPORTER, (violation: string) => {
    problems.cspViolations.push(violation);
  });
  await page.addInitScript((reporter) => {
    document.addEventListener('securitypolicyviolation', (event) => {
      const report = (window as unknown as Record<string, unknown>)[reporter];
      if (typeof report === 'function') {
        (report as (violation: string) => void)(
          `${event.effectiveDirective} <- ${event.blockedURI}`,
        );
      }
    });
  }, CSP_REPORTER);
}

interface Fixtures {
  /** Problems seen on the page; checked automatically after each test. */
  problems: PageProblems;
}

export const test = base.extend<Fixtures>({
  problems: [
    async ({ page }, provide) => {
      const problems: PageProblems = {
        consoleErrors: [],
        pageErrors: [],
        cspViolations: [],
        failedResponses: [],
        inspectedByTest: false,
        expectedFailures: [],
        seenExpectedFailures: [],
        expectFailure(status, method, path) {
          problems.expectedFailures.push(
            `${String(status)} ${method} ${path}`,
          );
        },
      };
      await watch(page, problems);
      await provide(problems);
      if (!problems.inspectedByTest) {
        expect
          .soft(problems.cspViolations, 'CSP violations on the page')
          .toEqual([]);
        expect
          .soft(problems.consoleErrors, 'console errors on the page')
          .toEqual([]);
        expect
          .soft(problems.pageErrors, 'uncaught page errors')
          .toEqual([]);
        expect
          .soft(problems.failedResponses, 'unexpected failed responses')
          .toEqual([]);
        expect
          .soft(
            [...new Set(problems.seenExpectedFailures)].sort(),
            'the failed responses the test announced were all seen',
          )
          .toEqual([...new Set(problems.expectedFailures)].sort());
      }
    },
    { auto: true },
  ],
});

export { expect };

/** The eleven main-navigation entries an `admin` sees, in order. */
export const ADMIN_NAV_LABELS = [
  'Dashboard',
  'Analytics Overview',
  'URL Pairs',
  'Visitor Profiles',
  'Fingerprints',
  'IP Addresses',
  'Referrers',
  'Console Users',
  'Audit Log',
  'Exports',
  'Settings',
] as const;

/**
 * The six entries a `read-only` user sees, in order: everything else -
 * the identity explorer, Console Users, the Audit Log - is Admin-only.
 */
export const READ_ONLY_NAV_LABELS = [
  'Dashboard',
  'Analytics Overview',
  'URL Pairs',
  'Referrers',
  'Exports',
  'Settings',
] as const;

/** Name of the session cookie (ADR 0004 §2). */
export const SESSION_COOKIE = 'admin_session';

/** Text of the generic rejected-credentials message. */
export const LOGIN_ERROR_INVALID = 'Invalid username or password.';

/** Text shown when login attempts are throttled. */
export const LOGIN_ERROR_THROTTLED =
  'Too many sign-in attempts. Please wait a moment and try again.';

/**
 * Fills and submits the login form on the current page.
 *
 * @param page A page showing `/admin/login`.
 * @param username Username to type.
 * @param passphrase Sign-in secret to type.
 */
export async function submitLogin(
  page: Page,
  username: string,
  passphrase: string,
): Promise<void> {
  await page.getByLabel('Username').fill(username);
  await page.getByLabel('Password').fill(passphrase);
  await page.getByRole('button', { name: 'Sign in' }).click();
}

async function signIn(
  page: Page,
  url: (path: string) => string,
): Promise<void> {
  const { username, passphrase } = backend();
  await page.goto(url('/admin/login'));
  await submitLogin(page, username, passphrase);
  await expect(page).toHaveURL(url('/admin/dashboard'));
  await expect(
    page.getByRole('heading', { level: 1, name: 'Dashboard' }),
  ).toBeVisible();
}

/**
 * Signs the seeded admin in through the UI and waits for the dashboard.
 *
 * @param page Any page of a fresh browser context.
 */
export async function signInAsAdmin(page: Page): Promise<void> {
  await signIn(page, appUrl);
}

/**
 * Signs the seeded admin in to the analytics backend (see `analyticsUrl`)
 * through the UI and waits for its dashboard.
 *
 * @param page Any page of a fresh browser context.
 */
export async function signInToAnalytics(page: Page): Promise<void> {
  await signIn(page, analyticsUrl);
}

/**
 * Signs the seeded admin in to the tracking backend (see `trackingUrl`)
 * through the UI and waits for its dashboard.
 *
 * @param page Any page of a fresh browser context.
 */
export async function signInToTracking(page: Page): Promise<void> {
  await signIn(page, trackingUrl);
}

/**
 * Signs the seeded admin in to the exports backend (see `exportsUrl`)
 * through the UI and waits for its dashboard.
 *
 * @param page Any page of a fresh browser context.
 */
export async function signInToExports(page: Page): Promise<void> {
  await signIn(page, exportsUrl);
}

/** Whether the whole suite is skipped (no backend binary). */
export const SKIP_SUITE = backendUnavailable;
