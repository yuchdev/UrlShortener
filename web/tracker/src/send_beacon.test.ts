import { describe, expect, it, vi } from 'vitest';

import { MAX_BODY_BYTES } from './payload';
import {
  FINGERPRINT_PATH,
  REDIRECT_BEACON_PATH,
  postTracking,
  sendFingerprint,
  sendRedirectBeacon,
} from './send_beacon';

const BODY = '{"slug":"abc123","provider":"thumbmark","collected_at":1733400000}';

function readBlob(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(new Error('unreadable blob'));
    reader.readAsText(blob);
  });
}

describe('postTracking', () => {
  it('posts a JSON blob with navigator.sendBeacon and does not touch fetch', async () => {
    const sendBeacon = vi.fn<(url: string, data: Blob) => boolean>(() => true);
    const fetch = vi.fn(() => Promise.resolve());

    expect(postTracking(FINGERPRINT_PATH, BODY, { sendBeacon, fetch })).toBe(true);

    expect(sendBeacon).toHaveBeenCalledTimes(1);
    const [url, blob] = sendBeacon.mock.calls[0] ?? [];
    expect(url).toBe('/api/v1/tracking/fingerprint');
    expect(blob).toBeInstanceOf(Blob);
    expect(blob?.type).toBe('application/json');
    expect(await readBlob(blob as Blob)).toBe(BODY);
    expect(fetch).not.toHaveBeenCalled();
  });

  it('falls back to fetch with keepalive when sendBeacon is unavailable', () => {
    const fetch = vi.fn<(url: string, init: RequestInit) => Promise<unknown>>(() => Promise.resolve());

    expect(postTracking(REDIRECT_BEACON_PATH, BODY, { fetch })).toBe(true);

    expect(fetch).toHaveBeenCalledTimes(1);
    expect(fetch).toHaveBeenCalledWith('/api/v1/tracking/redirect-beacon', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: BODY,
      keepalive: true,
      credentials: 'omit',
      cache: 'no-store',
    });
  });

  it('falls back to fetch when sendBeacon throws', () => {
    const sendBeacon = vi.fn(() => {
      throw new TypeError('unsupported blob type');
    });
    const fetch = vi.fn(() => Promise.resolve());

    expect(postTracking(FINGERPRINT_PATH, BODY, { sendBeacon, fetch })).toBe(true);
    expect(sendBeacon).toHaveBeenCalledTimes(1);
    expect(fetch).toHaveBeenCalledTimes(1);
  });

  it('does not retry when the browser refuses to queue the beacon', () => {
    const sendBeacon = vi.fn(() => false);
    const fetch = vi.fn(() => Promise.resolve());

    expect(postTracking(FINGERPRINT_PATH, BODY, { sendBeacon, fetch })).toBe(false);
    expect(sendBeacon).toHaveBeenCalledTimes(1);
    expect(fetch).not.toHaveBeenCalled();
  });

  it('sends nothing when the body exceeds the route limit', () => {
    const sendBeacon = vi.fn(() => true);
    const fetch = vi.fn(() => Promise.resolve());
    const atLimit = 'a'.repeat(MAX_BODY_BYTES);

    expect(postTracking(FINGERPRINT_PATH, atLimit, { sendBeacon, fetch })).toBe(true);
    expect(sendBeacon).toHaveBeenCalledTimes(1);

    expect(postTracking(FINGERPRINT_PATH, `${atLimit}a`, { sendBeacon, fetch })).toBe(
      false,
    );
    // Multi-byte text is measured in bytes, not characters.
    expect(
      postTracking(FINGERPRINT_PATH, 'é'.repeat(MAX_BODY_BYTES / 2 + 1), {
        sendBeacon,
        fetch,
      }),
    ).toBe(false);
    expect(sendBeacon).toHaveBeenCalledTimes(1);
    expect(fetch).not.toHaveBeenCalled();
  });

  it.each([400, 413, 415, 429, 500])(
    'ignores an HTTP %i answer on the fetch path',
    async (status) => {
      const json = vi.fn();
      const text = vi.fn();
      const fetch = vi.fn(() => Promise.resolve({ ok: false, status, json, text }));

      expect(postTracking(FINGERPRINT_PATH, BODY, { fetch })).toBe(true);
      await Promise.resolve();

      expect(fetch).toHaveBeenCalledTimes(1);
      expect(json).not.toHaveBeenCalled();
      expect(text).not.toHaveBeenCalled();
    },
  );

  it('swallows a rejected fetch without retrying', async () => {
    const unhandled = vi.fn();
    process.on('unhandledRejection', unhandled);
    const fetch = vi.fn(() => Promise.reject(new TypeError('network down')));

    expect(postTracking(FINGERPRINT_PATH, BODY, { fetch })).toBe(true);
    await new Promise((resolve) => setTimeout(resolve, 0));
    process.off('unhandledRejection', unhandled);

    expect(fetch).toHaveBeenCalledTimes(1);
    expect(unhandled).not.toHaveBeenCalled();
  });

  it('swallows a fetch that throws synchronously', () => {
    const fetch = vi.fn(() => {
      throw new Error('blocked by policy');
    });
    expect(postTracking(FINGERPRINT_PATH, BODY, { fetch })).toBe(false);
    expect(fetch).toHaveBeenCalledTimes(1);
  });

  it('is a no-op without any transport', () => {
    expect(postTracking(FINGERPRINT_PATH, BODY, {})).toBe(false);
  });

  it('uses the browser transports by default', () => {
    const sendBeacon = vi.fn<(url: string, data: Blob) => boolean>(() => true);
    const fetch = vi.fn();
    Object.defineProperty(navigator, 'sendBeacon', {
      configurable: true,
      value: sendBeacon,
    });
    vi.stubGlobal('fetch', fetch);
    try {
      expect(sendFingerprint(BODY)).toBe(true);
      expect(sendRedirectBeacon(BODY)).toBe(true);
    } finally {
      Reflect.deleteProperty(navigator, 'sendBeacon');
    }
    expect(sendBeacon.mock.calls.map(([url]) => url)).toEqual([
      '/api/v1/tracking/fingerprint',
      '/api/v1/tracking/redirect-beacon',
    ]);
    expect(fetch).not.toHaveBeenCalled();
  });
});
