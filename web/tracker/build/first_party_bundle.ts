import type { Plugin } from 'vite';

/**
 * Remote endpoints hard-coded in the pinned ThumbmarkJS build. The tracker
 * never enables the code paths that use them (no API key, `logging: false`,
 * `collect_beacon: false`), but the strings would still ship in the bundle.
 * They are rewritten at build time so the emitted file names no third-party
 * origin at all (threat model T-215 / D3).
 *
 * The list is tied to the pinned version: when ThumbmarkJS is upgraded and an
 * endpoint is added, renamed or removed, the build fails until this list is
 * reviewed.
 */
export const THUMBMARK_REMOTE_ENDPOINTS: readonly string[] = [
  'https://api.thumbmarkjs.com',
  'https://collect.thumbmarkjs.com/beacon',
  'https://experimental.thumbmarkjs.com/experimental.min.js',
];

/** A URL that can never leave the browser; replaces every remote endpoint. */
export const INERT_URL = 'about:invalid';

const THUMBMARK_MODULE = /[\\/]@thumbmarkjs[\\/]thumbmarkjs[\\/]/;

/** Any absolute network URL, or a ThumbmarkJS-hosted name in any form. */
const THIRD_PARTY_PATTERNS: readonly RegExp[] = [
  /\b(?:https?|wss?|ftp):\/\/[^\s"'`)]*/gi,
  /[a-z0-9.-]*thumbmarkjs\.com/gi,
];

/**
 * Lists every third-party reference found in `code`.
 * @param code Source text to scan.
 * @returns The distinct offending substrings; empty when the text is clean.
 */
export function findThirdPartyReferences(code: string): string[] {
  const found = new Set<string>();
  for (const pattern of THIRD_PARTY_PATTERNS) {
    for (const match of code.matchAll(pattern)) {
      found.add(match[0]);
    }
  }
  return [...found];
}

/**
 * Rewrites the remote endpoints in the ThumbmarkJS module source.
 * @param code The ThumbmarkJS module source.
 * @returns The source with every listed endpoint replaced by `INERT_URL`.
 * @throws Error when a listed endpoint is missing, or when any other
 *   third-party reference remains afterwards (the pin drifted).
 */
export function neutralizeThumbmarkEndpoints(code: string): string {
  let out = code;
  for (const endpoint of THUMBMARK_REMOTE_ENDPOINTS) {
    if (!out.includes(endpoint)) {
      throw new Error(
        `first-party-bundle: expected ThumbmarkJS endpoint not found: ${endpoint}`,
      );
    }
    out = out.split(endpoint).join(INERT_URL);
  }
  const remaining = findThirdPartyReferences(out);
  if (remaining.length > 0) {
    throw new Error(
      `first-party-bundle: unreviewed remote reference in ThumbmarkJS: ${remaining.join(', ')}`,
    );
  }
  return out;
}

/**
 * Vite plugin that keeps the tracker bundle first-party only: it neutralizes
 * ThumbmarkJS's remote endpoints on the way in and fails the build if any
 * emitted chunk still names an absolute network URL on the way out.
 * @returns The plugin.
 */
export function firstPartyBundle(): Plugin {
  let sawThumbmark = false;
  return {
    name: 'first-party-bundle',
    enforce: 'pre',
    transform(code, id) {
      if (!THUMBMARK_MODULE.test(id)) {
        return null;
      }
      sawThumbmark = true;
      return { code: neutralizeThumbmarkEndpoints(code), map: null };
    },
    generateBundle(_options, bundle) {
      if (!sawThumbmark) {
        this.error('first-party-bundle: ThumbmarkJS was not part of the build');
      }
      for (const [fileName, output] of Object.entries(bundle)) {
        const text =
          output.type === 'chunk' ? output.code : String(output.source);
        const offending = findThirdPartyReferences(text);
        if (offending.length > 0) {
          this.error(
            `first-party-bundle: ${fileName} references a third-party origin: ${offending.join(', ')}`,
          );
        }
      }
    },
  };
}
