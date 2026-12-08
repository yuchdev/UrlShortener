import { describe, expect, it } from 'vitest';

import {
  MAX_COLLECTION_DURATION_MS,
  boundText,
  buildFingerprintPayload,
  buildRedirectBeaconPayload,
  isValidSlug,
  utf8ByteLength,
} from './payload';

const CHROME_WINDOWS =
  'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36';

// Envelope keys plus the signal names the server reads
// (src/fingerprint/fingerprint_normalizer.cpp).
const SERVER_KEYS = new Set([
  'slug',
  'provider',
  'visitor_id',
  'fingerprint',
  'request_id',
  'confidence',
  'collected_at',
  'collection_duration_ms',
  'browser_family',
  'browser_major_version',
  'os_family',
  'device_class',
  'bot',
  'incognito',
  'vpn',
  'proxy',
  'tor',
  'relay',
  'datacenter',
  'tampering',
  'tampering_confidence',
  'anomaly_score',
  'anti_detect_browser',
  'virtual_machine',
  'developer_tools',
]);

const collected = {
  fingerprint: '0123456789abcdef0123456789abcdef',
  browserName: 'Chrome',
  browserVersion: '120.0.6099.71',
  durationMs: 36.6,
};

describe('isValidSlug', () => {
  it('accepts the server slug grammar', () => {
    expect(isValidSlug('abc123')).toBe(true);
    expect(isValidSlug('A-b_c')).toBe(true);
    expect(isValidSlug('a'.repeat(64))).toBe(true);
  });

  it('rejects everything else', () => {
    for (const bad of ['', 'ab', '-abc', 'bad/slug!!', 'a'.repeat(65), 'a b c']) {
      expect(isValidSlug(bad)).toBe(false);
    }
    expect(isValidSlug(undefined)).toBe(false);
    expect(isValidSlug(123456)).toBe(false);
  });
});

describe('boundText', () => {
  it('strips control characters', () => {
    expect(boundText('Chr\u0000o\u001fme\u007f\u0085\n', 128)).toBe('Chrome');
  });

  it('caps by UTF-8 bytes without splitting a code point', () => {
    expect(boundText('a'.repeat(300), 128)).toHaveLength(128);
    const capped = boundText('é'.repeat(100), 5);
    expect(capped).toBe('éé');
    expect(utf8ByteLength(capped)).toBeLessThanOrEqual(5);
    expect(boundText('😀😀', 7)).toBe('😀');
  });

  it('returns an empty string for a non-string', () => {
    expect(boundText(42, 128)).toBe('');
    expect(boundText({ toString: () => 'x' }, 128)).toBe('');
  });
});

describe('buildFingerprintPayload', () => {
  it('produces the exact fingerprint body', () => {
    const payload = buildFingerprintPayload(
      'abc123',
      collected,
      { userAgent: CHROME_WINDOWS, maxTouchPoints: 0, webdriver: false },
      1733400000.9,
    );
    expect(JSON.stringify(payload)).toBe(
      '{"slug":"abc123","provider":"thumbmark",' +
        '"fingerprint":"0123456789abcdef0123456789abcdef",' +
        '"collected_at":1733400000,"collection_duration_ms":37,' +
        '"browser_family":"Chrome","browser_major_version":"120",' +
        '"os_family":"Windows","device_class":"desktop","bot":false}',
    );
  });

  it('copies only allowlisted keys from its inputs', () => {
    const noisy = {
      ...collected,
      components: { canvas: 'raw-canvas-data', fonts: ['Arial'] },
      visitor_id: 'client-claimed',
      visitor_hash: 'f'.repeat(64),
      fingerprint_hash: 'e'.repeat(64),
      vpn: true,
      risk_score: 0,
    };
    const hints = {
      userAgent: CHROME_WINDOWS,
      maxTouchPoints: 0,
      webdriver: false,
      language: 'en-GB',
      plugins: ['x'],
    };
    const payload = buildFingerprintPayload('abc123', noisy, hints, 1733400000);
    expect(payload).not.toBeNull();
    const keys = Object.keys(payload ?? {});
    expect(keys).toEqual([
      'slug',
      'provider',
      'fingerprint',
      'collected_at',
      'collection_duration_ms',
      'browser_family',
      'browser_major_version',
      'os_family',
      'device_class',
      'bot',
    ]);
    for (const key of keys) {
      expect(SERVER_KEYS.has(key)).toBe(true);
      expect(key.endsWith('_hash')).toBe(false);
    }
    const body = JSON.stringify(payload);
    expect(body).not.toContain('raw-canvas-data');
    expect(body).not.toContain('client-claimed');
    // The raw user agent is never part of the body.
    expect(body).not.toContain('Mozilla');
  });

  it('returns null without a usable fingerprint', () => {
    const hints = { userAgent: CHROME_WINDOWS };
    for (const fingerprint of [
      '',
      undefined,
      12345678,
      'short',
      'has space in it',
      '"},"slug":"other"',
      'a'.repeat(129),
    ]) {
      expect(
        buildFingerprintPayload('abc123', { fingerprint }, hints, 1),
      ).toBeNull();
    }
  });

  it('bounds or omits every optional value', () => {
    const payload = buildFingerprintPayload(
      'abc123',
      {
        fingerprint: collected.fingerprint,
        browserName: '<img src=x onerror=1>',
        browserVersion: 'unknown',
        durationMs: 9e9,
      },
      { userAgent: '', webdriver: 'yes' },
      1733400000,
    );
    expect(payload).toEqual({
      slug: 'abc123',
      provider: 'thumbmark',
      fingerprint: collected.fingerprint,
      collected_at: 1733400000,
      collection_duration_ms: MAX_COLLECTION_DURATION_MS,
      bot: false,
    });

    const negative = buildFingerprintPayload(
      'abc123',
      { ...collected, browserName: 'unknown', durationMs: -5 },
      {},
      1,
    );
    expect(negative?.collection_duration_ms).toBe(0);
    expect(negative).not.toHaveProperty('browser_family');

    const noDuration = buildFingerprintPayload(
      'abc123',
      { ...collected, durationMs: Number.NaN, browserName: 'x'.repeat(200) },
      {},
      1,
    );
    expect(noDuration).not.toHaveProperty('collection_duration_ms');
    expect(noDuration).not.toHaveProperty('browser_family');
  });

  it('reports automation only for navigator.webdriver === true', () => {
    const bot = buildFingerprintPayload('abc123', collected, { webdriver: true }, 1);
    expect(bot?.bot).toBe(true);
  });

  it.each([
    [CHROME_WINDOWS, 0, 'Windows', 'desktop'],
    [
      'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Safari/605.1.15',
      0,
      'macOS',
      'desktop',
    ],
    [
      'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Safari/605.1.15',
      5,
      'iOS',
      'tablet',
    ],
    [
      'Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Mobile/15E148 Safari/604.1',
      5,
      'iOS',
      'mobile',
    ],
    [
      'Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Mobile Safari/537.36',
      5,
      'Android',
      'mobile',
    ],
    [
      'Mozilla/5.0 (Linux; Android 14; SM-X710) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36',
      5,
      'Android',
      'tablet',
    ],
    [
      'Mozilla/5.0 (X11; Linux x86_64; rv:121.0) Gecko/20100101 Firefox/121.0',
      0,
      'Linux',
      'desktop',
    ],
    [
      'Mozilla/5.0 (X11; CrOS x86_64 14541.0.0) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36',
      0,
      'ChromeOS',
      'desktop',
    ],
  ])('derives coarse OS and device class (%#)', (userAgent, touch, os, device) => {
    const payload = buildFingerprintPayload(
      'abc123',
      collected,
      { userAgent, maxTouchPoints: touch },
      1,
    );
    expect(payload?.os_family).toBe(os);
    expect(payload?.device_class).toBe(device);
  });

  it('omits os_family for an unrecognised user agent', () => {
    const payload = buildFingerprintPayload(
      'abc123',
      collected,
      { userAgent: 'curl/8.4.0' },
      1,
    );
    expect(payload).not.toHaveProperty('os_family');
    expect(payload?.device_class).toBe('desktop');
  });
});

describe('buildRedirectBeaconPayload', () => {
  it('produces the exact beacon body', () => {
    expect(JSON.stringify(buildRedirectBeaconPayload('abc123', 1733400000.4))).toBe(
      '{"slug":"abc123","provider":"thumbmark","collected_at":1733400000}',
    );
  });
});
