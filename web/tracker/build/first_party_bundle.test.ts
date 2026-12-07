// @vitest-environment node

import { readFileSync } from 'node:fs';
import { join } from 'node:path';

import { describe, expect, it } from 'vitest';

import {
  INERT_URL,
  THUMBMARK_REMOTE_ENDPOINTS,
  findThirdPartyReferences,
  neutralizeThumbmarkEndpoints,
} from './first_party_bundle';

const THUMBMARK_BUILD = readFileSync(
  join(
    import.meta.dirname,
    '..',
    'node_modules',
    '@thumbmarkjs',
    'thumbmarkjs',
    'dist',
    'thumbmark.esm.js',
  ),
  'utf8',
);

describe('findThirdPartyReferences', () => {
  it('finds absolute network URLs and ThumbmarkJS host names', () => {
    expect(
      findThirdPartyReferences(
        'fetch("https://cdn.example/x.js"); new WebSocket(`wss://h.example`); "api.thumbmarkjs.com"',
      ).sort(),
    ).toEqual(['api.thumbmarkjs.com', 'https://cdn.example/x.js', 'wss://h.example']);
  });

  it('accepts first-party paths and scheme checks', () => {
    expect(
      findThirdPartyReferences(
        'navigator.sendBeacon("/api/v1/tracking/fingerprint"); location.protocol === "https:"; fetch("about:invalid/log")',
      ),
    ).toEqual([]);
  });
});

describe('neutralizeThumbmarkEndpoints', () => {
  it('removes every remote endpoint from the pinned ThumbmarkJS build', () => {
    expect(findThirdPartyReferences(THUMBMARK_BUILD).length).toBeGreaterThan(0);

    const out = neutralizeThumbmarkEndpoints(THUMBMARK_BUILD);

    expect(findThirdPartyReferences(out)).toEqual([]);
    expect(out.split(INERT_URL).length - 1).toBe(THUMBMARK_REMOTE_ENDPOINTS.length);
    expect(out.length).toBeLessThan(THUMBMARK_BUILD.length);
  });

  it('fails when a listed endpoint is no longer present', () => {
    expect(() => neutralizeThumbmarkEndpoints('export const a = 1;')).toThrow(
      /expected ThumbmarkJS endpoint not found/,
    );
  });

  it('fails when the library gains an endpoint that was not reviewed', () => {
    const drifted = `${THUMBMARK_BUILD}\nfetch("https://new.example/collect");`;
    expect(() => neutralizeThumbmarkEndpoints(drifted)).toThrow(
      /unreviewed remote reference/,
    );
  });
});
