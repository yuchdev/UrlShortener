// @vitest-environment node
//
// Supply-chain and boundary checks on the package itself (T-215 / D3, T-214).

import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';

import { describe, expect, it } from 'vitest';

const ROOT = join(import.meta.dirname, '..');
const THUMBMARK = '@thumbmarkjs/thumbmarkjs';
const THUMBMARK_VERSION = '1.13.0';
const THUMBMARK_INTEGRITY =
  'sha512-gToD1GTg/dIvWN+It9HUBfZF70Wm43r3Uyt0kjcK80NZ4CpgR7d5Ige/SPnhNlIIMJVaE0tXNv4atpdvm5KYmg==';

interface Manifest {
  version?: string;
  dependencies?: Record<string, string>;
  devDependencies?: Record<string, string>;
}

interface Lockfile {
  packages: Record<
    string,
    { version?: string; resolved?: string; integrity?: string } & Manifest
  >;
}

function readJson<T>(...segments: string[]): T {
  return JSON.parse(readFileSync(join(ROOT, ...segments), 'utf8')) as T;
}

function shippedSources(): { name: string; text: string }[] {
  return readdirSync(join(ROOT, 'src'))
    .filter((name) => name.endsWith('.ts') && !name.endsWith('.test.ts'))
    .map((name) => ({
      name,
      text: readFileSync(join(ROOT, 'src', name), 'utf8'),
    }));
}

describe('dependency pinning', () => {
  const manifest = readJson<Manifest>('package.json');
  const lock = readJson<Lockfile>('package-lock.json');

  it('pins ThumbmarkJS to one exact version as the only runtime dependency', () => {
    expect(manifest.dependencies).toEqual({ [THUMBMARK]: THUMBMARK_VERSION });
  });

  it('pins every dependency to an exact version', () => {
    const all = { ...manifest.dependencies, ...manifest.devDependencies };
    for (const [name, range] of Object.entries(all)) {
      expect(range, name).toMatch(/^\d+\.\d+\.\d+$/);
    }
  });

  it('locks ThumbmarkJS by registry tarball and integrity hash', () => {
    expect(lock.packages['']?.dependencies).toEqual({
      [THUMBMARK]: THUMBMARK_VERSION,
    });
    const entry = lock.packages[`node_modules/${THUMBMARK}`];
    expect(entry?.version).toBe(THUMBMARK_VERSION);
    expect(entry?.integrity).toBe(THUMBMARK_INTEGRITY);
    expect(entry?.resolved).toBe(
      `https://registry.npmjs.org/${THUMBMARK}/-/thumbmarkjs-${THUMBMARK_VERSION}.tgz`,
    );
    // ThumbmarkJS brings no transitive runtime dependency of its own.
    expect(entry?.dependencies).toBeUndefined();
  });

  it('has the locked ThumbmarkJS version installed', () => {
    const installed = readJson<Manifest>('node_modules', THUMBMARK, 'package.json');
    expect(installed.version).toBe(THUMBMARK_VERSION);
  });
});

describe('shipped sources', () => {
  const sources = shippedSources();

  it('exist', () => {
    expect(sources.map((source) => source.name).sort()).toEqual([
      'consent.ts',
      'fingerprint_client.ts',
      'index.ts',
      'payload.ts',
      'send_beacon.ts',
    ]);
  });

  it('import only ThumbmarkJS and each other, never web/admin', () => {
    const specifiers = sources.flatMap((source) =>
      [...source.text.matchAll(/from\s+'([^']+)'/g)].map((match) => match[1]),
    );
    expect(specifiers.length).toBeGreaterThan(0);
    for (const specifier of specifiers) {
      expect(specifier === THUMBMARK || /^\.\/[a-z_]+$/.test(specifier ?? '')).toBe(
        true,
      );
    }
  });

  it('reference no browser storage API in code', () => {
    const banned =
      /\b(?:localStorage|sessionStorage|indexedDB|cookieStore|caches)\s*[.[(]|document\.cookie/;
    for (const source of sources) {
      const code = source.text
        .replace(/\/\*[\s\S]*?\*\//g, '')
        .replace(/^\s*\/\/.*$/gm, '');
      expect(banned.test(code), source.name).toBe(false);
    }
  });

  it('name no absolute URL', () => {
    for (const source of sources) {
      expect(/\b(?:https?|wss?):\/\//.test(source.text), source.name).toBe(false);
    }
  });
});
