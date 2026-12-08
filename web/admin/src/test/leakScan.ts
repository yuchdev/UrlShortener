/**
 * The pure halves of the leak scans (`secretScan.ts`, `hashScan.ts`):
 * functions over plain values with no dependency on Vitest, the DOM or
 * the MSW mock - so the Playwright e2e specs, which run against the real
 * server in another process, apply **the same** rules as the unit tests
 * (`e2e/leaks.ts`).
 */

/**
 * Collects every string reachable from a value: own properties of objects
 * (non-enumerable ones included, so an `Error`'s `message` is seen), array
 * items, `Map` / `Set` contents. Functions are not entered.
 *
 * @param root Where to start.
 * @returns All strings found, property names included.
 */
export function reachableStrings(root: unknown): string[] {
  const found: string[] = [];
  const seen = new Set<object>();
  const visit = (value: unknown, depth: number): void => {
    if (typeof value === 'string') {
      found.push(value);
      return;
    }
    if (typeof value !== 'object' || value === null || depth > 12) {
      return;
    }
    if (seen.has(value)) {
      return;
    }
    seen.add(value);
    if (value instanceof Map) {
      for (const [key, item] of value) {
        visit(key, depth + 1);
        visit(item, depth + 1);
      }
      return;
    }
    if (value instanceof Set) {
      for (const item of value) {
        visit(item, depth + 1);
      }
      return;
    }
    for (const name of Object.getOwnPropertyNames(value)) {
      found.push(name);
      let item: unknown;
      try {
        item = (value as Record<string, unknown>)[name];
      } catch {
        continue;
      }
      visit(item, depth + 1);
    }
  };
  visit(root, 0);
  return found;
}

/** A run of 64 or more hex digits, anywhere in a text. */
export const DIGEST_RUN = /[0-9a-fA-F]{64,}/;

/** A key name that ends in `_hash`. */
export const HASH_KEY = /_hash$/i;

/**
 * Lists what in a JSON-like value breaks the rule.
 *
 * @param value A parsed response body, a fixture, a cache entry.
 * @param path Where `value` sits, for the report.
 * @returns One line per violation: the path of each `*_hash` key and of
 *   each string holding a 64-hex-digit run. Empty when the value is clean.
 */
export function findHashLeaks(value: unknown, path = '$'): string[] {
  if (typeof value === 'string') {
    return DIGEST_RUN.test(value) ? [`${path}: digest-shaped value`] : [];
  }
  if (Array.isArray(value)) {
    return value.flatMap((item, index) =>
      findHashLeaks(item, `${path}[${String(index)}]`),
    );
  }
  if (typeof value !== 'object' || value === null) {
    return [];
  }
  return Object.entries(value).flatMap(([key, item]) => [
    ...(HASH_KEY.test(key) ? [`${path}.${key}: key ends in _hash`] : []),
    ...findHashLeaks(item, `${path}.${key}`),
  ]);
}

/**
 * The spellings under which a secret could leak: as it is, URL-encoded,
 * and without surrounding blanks.
 *
 * @param secret The secret (a password a form submitted).
 * @returns The distinct, non-empty spellings to search for.
 */
export function secretVariants(secret: string): string[] {
  return [
    ...new Set([secret, encodeURIComponent(secret), secret.trim()]),
  ].filter((variant) => variant !== '');
}

/**
 * Tells whether a text holds a secret in any of its spellings.
 *
 * @param text Where to look.
 * @param secret The secret.
 * @returns `true` when `text` contains it.
 */
export function holdsSecret(text: string, secret: string): boolean {
  return secretVariants(secret).some((variant) => text.includes(variant));
}
