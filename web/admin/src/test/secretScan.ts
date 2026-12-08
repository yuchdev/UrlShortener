import type { QueryClient } from '@tanstack/react-query';
import { expect } from 'vitest';

import { reachableStrings, secretVariants } from './leakScan';
import { mockBackend } from './msw/mockBackend';

export { reachableStrings };

/** Where {@link expectSecretNowhere} looks beyond the document. */
export interface SecretScanTargets {
  /** The application's query client (query and mutation caches). */
  queryClient: QueryClient;
  /** The current location, e.g. `router.history.location.href`. */
  href: string;
  /** Everything written to the console so far (spied `console.*` calls). */
  logged?: readonly unknown[];
}

/**
 * Asserts that a secret (a password a form just submitted) is retained
 * nowhere the console could leak it from:
 *
 *  - the document: no text node, no attribute (`value` included) and no
 *    form control's live value;
 *  - the React Query cache: no query key, data or error;
 *  - the mutation cache: no variables, data, error or context;
 *  - the location (path, search, hash);
 *  - the URL of any request the mock backend saw (bodies are not part of
 *    a URL; a secret belongs in the body only);
 *  - anything logged to the console.
 *
 * @param secret The secret to look for.
 * @param targets See {@link SecretScanTargets}.
 */
export function expectSecretNowhere(
  secret: string,
  targets: SecretScanTargets,
): void {
  expect(secret.length).toBeGreaterThan(0);
  const variants = secretVariants(secret);
  const holds = (text: string) =>
    variants.some((variant) => text.includes(variant));

  expect(holds(document.documentElement.outerHTML)).toBe(false);
  for (const control of document.querySelectorAll('input, textarea, select')) {
    expect(
      holds((control as HTMLInputElement).value),
      'a form control still holds the secret',
    ).toBe(false);
  }

  const queries = targets.queryClient
    .getQueryCache()
    .getAll()
    .map((query) => [query.queryKey, query.state, query.meta]);
  expect(
    reachableStrings(queries).some(holds),
    'the query cache holds the secret',
  ).toBe(false);

  const mutations = targets.queryClient
    .getMutationCache()
    .getAll()
    .map((mutation) => [mutation.state, mutation.options.mutationKey]);
  expect(
    reachableStrings(mutations).some(holds),
    'the mutation cache holds the secret',
  ).toBe(false);

  expect(holds(targets.href), 'the location holds the secret').toBe(false);
  for (const request of mockBackend.requests) {
    expect(holds(request.path), 'a request URL holds the secret').toBe(false);
  }
  expect(
    reachableStrings(targets.logged ?? []).some(holds),
    'the secret was logged',
  ).toBe(false);
}
