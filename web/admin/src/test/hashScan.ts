import type { QueryClient } from '@tanstack/react-query';
import { expect } from 'vitest';

import { DIGEST_RUN, findHashLeaks, HASH_KEY, reachableStrings } from './leakScan';
import { mockBackend } from './msw/mockBackend';

export { findHashLeaks };

/**
 * Regression scans for the rule that no stored keyed digest ever reaches
 * the console (Task 05.0, T-168): no key whose name ends in `_hash`, and
 * no value shaped like a 64-hex-digit digest - in a response body, in the
 * query cache, in a URL, or on screen. The sibling of `expectSecretNowhere`
 * (which looks for one known secret); this one looks for a shape.
 */

/** Where {@link expectNoHashAnywhere} looks beyond the document. */
export interface HashScanTargets {
  /** The application's query client. */
  queryClient: QueryClient;
  /** The current location, e.g. `router.history.location.href`. */
  href: string;
}

/**
 * Asserts that nothing digest-shaped and nothing named `*_hash` is held
 * where the console could show or leak it from:
 *
 *  - the document: text, attributes (`href`, `title`, `value`, ...);
 *  - the React Query cache: keys, data and errors of every query except
 *    the session query, whose strings are role and permission names;
 *  - the location;
 *  - the URL of every request the mock backend saw.
 *
 * @param targets See {@link HashScanTargets}.
 */
export function expectNoHashAnywhere(targets: HashScanTargets): void {
  const html = document.documentElement.outerHTML;
  expect(DIGEST_RUN.test(html), 'the document holds a digest-shaped value').toBe(
    false,
  );
  expect(/_hash\b/i.test(html), 'the document names a *_hash field').toBe(
    false,
  );

  const cached = targets.queryClient
    .getQueryCache()
    .getAll()
    .filter((query) => query.queryKey[0] !== 'auth')
    .map((query) => [query.queryKey, query.state.data, query.state.error]);
  const strings = reachableStrings(cached);
  expect(
    strings.filter((text) => DIGEST_RUN.test(text)),
    'the query cache holds a digest-shaped value',
  ).toEqual([]);
  expect(
    strings.filter((text) => HASH_KEY.test(text)),
    'the query cache holds a *_hash key',
  ).toEqual([]);

  expect(DIGEST_RUN.test(targets.href), 'the location holds a digest').toBe(
    false,
  );
  for (const request of mockBackend.requests) {
    expect(
      DIGEST_RUN.test(request.path) || /_hash/i.test(request.path),
      `a request URL holds a digest or a *_hash parameter: ${request.path}`,
    ).toBe(false);
  }
}
