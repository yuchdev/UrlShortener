import type { Page } from '@playwright/test';

import {
  DIGEST_RUN,
  findHashLeaks,
  holdsSecret,
  reachableStrings,
} from '../src/test/leakScan';
import { API } from './env';
import { expect } from './fixtures';

/**
 * The leak scans of the unit tests (`src/test/secretScan.ts`,
 * `src/test/hashScan.ts`), applied to a real browser talking to the real
 * server. The rules themselves - what counts as holding a secret, what
 * counts as a digest or a `*_hash` key - are the shared, pure functions of
 * `src/test/leakScan.ts`; this module only gathers what a page can leak
 * from: the document, its form controls, the address, web storage, the
 * console, the URL of every request and the body of every API answer.
 */

/** What a page did while it was watched. */
export interface LeakLog {
  /** URL of every request the page sent. */
  urls: string[];
  /** Body of every non-session API answer, as `[path, text]`. */
  bodies: [path: string, text: string][];
  /** Text of every console message, whatever its level. */
  console: string[];
  /** Resolves once every answer seen so far has been read. */
  settled: () => Promise<void>;
}

/**
 * Starts recording what a page sends, receives and logs. Call it before
 * the page does anything of interest.
 *
 * Session answers (`/auth/*`) are left out of `bodies`: they carry the
 * CSRF token, which is a 64-hex value by design and never a stored digest.
 *
 * @param page The page.
 * @returns The live record.
 */
export function watchLeaks(page: Page): LeakLog {
  const pending = new Set<Promise<void>>();
  const log: LeakLog = {
    urls: [],
    bodies: [],
    console: [],
    settled: async () => {
      await Promise.all([...pending]);
    },
  };
  page.on('request', (request) => {
    log.urls.push(request.url());
  });
  page.on('console', (message) => {
    log.console.push(message.text());
  });
  page.on('response', (response) => {
    const { pathname } = new URL(response.url());
    if (!pathname.startsWith(`${API}/`) || pathname.startsWith(`${API}/auth/`)) {
      return;
    }
    const read = response
      .text()
      .then((text) => {
        log.bodies.push([pathname, text]);
      })
      .catch(() => undefined)
      .finally(() => {
        pending.delete(read);
      });
    pending.add(read);
  });
  return log;
}

/** What the page itself holds right now. */
interface PageState {
  html: string;
  controls: string[];
  href: string;
  storage: string[];
  cookie: string;
}

function pageState(page: Page): Promise<PageState> {
  return page.evaluate(() => {
    const dump = (store: Storage): string[] =>
      Array.from({ length: store.length }, (_, index) => {
        const key = store.key(index) ?? '';
        return `${key}=${store.getItem(key) ?? ''}`;
      });
    return {
      html: document.documentElement.outerHTML,
      controls: Array.from(
        document.querySelectorAll('input, textarea, select'),
        (control) => (control as HTMLInputElement).value,
      ),
      href: window.location.href,
      storage: [...dump(window.localStorage), ...dump(window.sessionStorage)],
      cookie: document.cookie,
    };
  });
}

/**
 * Asserts that a secret (a password a form just submitted, or one used to
 * create a user) is retained nowhere the console could leak it from: no
 * text node, attribute or live form value of the document, not the
 * address, web storage or a script-readable cookie, no console message,
 * no request URL (a secret belongs in a request BODY only) and no API
 * answer.
 *
 * @param page The page to inspect.
 * @param log What {@link watchLeaks} recorded for it.
 * @param secret The secret to look for.
 */
export async function expectSecretNowhere(
  page: Page,
  log: LeakLog,
  secret: string,
): Promise<void> {
  expect(secret.length).toBeGreaterThan(0);
  await log.settled();
  const state = await pageState(page);
  const holds = (text: string): boolean => holdsSecret(text, secret);

  expect(holds(state.html), 'the document holds the secret').toBe(false);
  expect(
    state.controls.some(holds),
    'a form control still holds the secret',
  ).toBe(false);
  expect(holds(state.href), 'the address holds the secret').toBe(false);
  expect(state.storage.some(holds), 'web storage holds the secret').toBe(false);
  expect(holds(state.cookie), 'a cookie holds the secret').toBe(false);
  expect(
    log.urls.filter(holds),
    'a request URL holds the secret',
  ).toEqual([]);
  expect(
    log.console.filter(holds),
    'the secret was logged to the console',
  ).toEqual([]);
  expect(
    log.bodies.filter(([, text]) => holds(text)).map(([path]) => path),
    'an API answer repeats the secret',
  ).toEqual([]);
}

/**
 * Asserts that nothing digest-shaped (64 or more hex digits) and nothing
 * named `*_hash` reached the page: not in the document, the address, a
 * request URL, or any non-session API answer.
 *
 * @param page The page to inspect.
 * @param log What {@link watchLeaks} recorded for it.
 */
export async function expectNoHashAnywhere(
  page: Page,
  log: LeakLog,
): Promise<void> {
  await log.settled();
  const state = await pageState(page);
  expect(
    DIGEST_RUN.test(state.html),
    'the document holds a digest-shaped value',
  ).toBe(false);
  expect(/_hash\b/i.test(state.html), 'the document names a *_hash field').toBe(
    false,
  );
  expect(DIGEST_RUN.test(state.href), 'the address holds a digest').toBe(false);
  expect(
    log.urls.filter((url) => DIGEST_RUN.test(url) || /_hash/i.test(url)),
    'a request URL holds a digest or a *_hash parameter',
  ).toEqual([]);
  const leaks: string[] = [];
  for (const [path, text] of log.bodies) {
    let body: unknown;
    try {
      body = JSON.parse(text);
    } catch {
      continue;
    }
    leaks.push(...findHashLeaks(body, path));
  }
  expect(leaks, 'an API answer holds a digest or a *_hash key').toEqual([]);
}

/**
 * Lists what in a parsed API answer breaks the no-digest rule, and whether
 * any string in it holds one of the given secrets.
 *
 * @param body A parsed JSON answer.
 * @param secrets Secrets that must not appear in it.
 * @returns One line per violation; empty when the answer is clean.
 */
export function leaksOf(body: unknown, secrets: readonly string[]): string[] {
  const strings = reachableStrings(body);
  return [
    ...findHashLeaks(body),
    ...secrets
      .filter((secret) => strings.some((text) => holdsSecret(text, secret)))
      .map((_, index) => `secret #${String(index)} is repeated`),
  ];
}
