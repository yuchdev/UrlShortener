// Runs the pinned ThumbmarkJS build for real (in jsdom) behind the tracker,
// with every storage and network API instrumented, to prove what the
// shipped configuration does and does not touch. Browser-level checks
// against a real server belong to subtask 05.

import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { createTracker } from './fingerprint_client';

const STORAGE_METHODS = ['getItem', 'setItem', 'removeItem', 'clear', 'key'] as const;

function readBlob(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(new Error('unreadable blob'));
    reader.readAsText(blob);
  });
}

function setNavigator(name: string, value: unknown): void {
  Object.defineProperty(navigator, name, { configurable: true, value });
}

describe('tracker with the real ThumbmarkJS build', () => {
  const sendBeacon = vi.fn<(url: string, data: Blob) => boolean>(() => true);
  const fetchSpy = vi.fn(() => Promise.reject(new Error('no network in tests')));
  const cookieRead = vi.fn(() => '');
  const cookieWrite = vi.fn();
  const indexedDbRead = vi.fn(() => undefined);
  const xhrOpen = vi.fn();
  let storageSpies: ReturnType<typeof vi.spyOn>[] = [];

  beforeEach(() => {
    sendBeacon.mockClear();
    fetchSpy.mockClear();
    cookieRead.mockClear();
    cookieWrite.mockClear();
    indexedDbRead.mockClear();
    xhrOpen.mockClear();
    // jsdom has no canvas: answer "no context" directly instead of through
    // its "not implemented" notice.
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockReturnValue(null);
    // jsdom's window has its own ArrayBuffer, while TextEncoder comes from
    // Node; ThumbmarkJS's hash checks `instanceof ArrayBuffer`, which only a
    // real browser's single realm satisfies. Line the two up for the test.
    vi.stubGlobal('ArrayBuffer', new TextEncoder().encode('').buffer.constructor);
    storageSpies = STORAGE_METHODS.map((method) =>
      vi.spyOn(Storage.prototype, method),
    );
    Object.defineProperty(document, 'cookie', {
      configurable: true,
      get: cookieRead,
      set: cookieWrite,
    });
    Object.defineProperty(window, 'indexedDB', {
      configurable: true,
      get: indexedDbRead,
    });
    vi.spyOn(XMLHttpRequest.prototype, 'open').mockImplementation(xhrOpen);
    vi.stubGlobal('fetch', fetchSpy);
    setNavigator('sendBeacon', sendBeacon);
  });

  afterEach(() => {
    for (const name of ['sendBeacon', 'globalPrivacyControl', 'doNotTrack']) {
      Reflect.deleteProperty(navigator, name);
    }
    Reflect.deleteProperty(document, 'cookie');
    Reflect.deleteProperty(window, 'indexedDB');
  });

  function expectNoStorageAccess(): void {
    for (const spy of storageSpies) {
      expect(spy).not.toHaveBeenCalled();
    }
    expect(window.localStorage).toHaveLength(0);
    expect(window.sessionStorage).toHaveLength(0);
    expect(cookieRead).not.toHaveBeenCalled();
    expect(cookieWrite).not.toHaveBeenCalled();
    expect(indexedDbRead).not.toHaveBeenCalled();
  }

  it('sends one first-party beacon, touches no storage and calls no other origin', async () => {
    const outcome = await createTracker().trackFingerprint('abc123');

    expect(outcome).toBe('sent');
    expect(sendBeacon).toHaveBeenCalledTimes(1);
    const [url, blob] = sendBeacon.mock.calls[0] ?? [];
    expect(url).toBe('/api/v1/tracking/fingerprint');
    expect(blob?.type).toBe('application/json');

    const body = JSON.parse(await readBlob(blob as Blob)) as Record<string, unknown>;
    expect(body.slug).toBe('abc123');
    expect(body.provider).toBe('thumbmark');
    expect(body.fingerprint).toMatch(/^[0-9a-f]{32}$/);
    expect(typeof body.collected_at).toBe('number');
    expect(Math.abs((body.collected_at as number) - Date.now() / 1000)).toBeLessThan(60);
    expect(body.bot).toBe(false);
    const allowed = new Set([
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
    for (const key of Object.keys(body)) {
      expect(allowed.has(key)).toBe(true);
    }

    // ThumbmarkJS's remote log, API and hosted collector all stay off.
    expect(fetchSpy).not.toHaveBeenCalled();
    expect(xhrOpen).not.toHaveBeenCalled();
    expectNoStorageAccess();
  });

  it('recomputes the same fingerprint on the next page load without storing it', async () => {
    await createTracker().trackFingerprint('abc123');
    await createTracker().trackFingerprint('abc123');

    expect(sendBeacon).toHaveBeenCalledTimes(2);
    const bodies = await Promise.all(
      sendBeacon.mock.calls.map(([, blob]) => readBlob(blob)),
    );
    const prints = bodies.map(
      (text) => (JSON.parse(text) as { fingerprint: string }).fingerprint,
    );
    expect(prints[0]).toBe(prints[1]);
    expectNoStorageAccess();
  });

  it.each([
    ['navigator.globalPrivacyControl', 'globalPrivacyControl', true],
    ['navigator.doNotTrack', 'doNotTrack', '1'],
  ])('is inert when %s is set', async (_label, name, value) => {
    setNavigator(name, value);
    const createElement = vi.spyOn(document, 'createElement');
    const userAgent = vi.spyOn(navigator, 'userAgent', 'get');
    const tracker = createTracker();

    expect(await tracker.trackFingerprint('abc123')).toBe('opted_out');
    expect(tracker.sendRedirectBeacon('abc123')).toBe('opted_out');

    // No fingerprint component ran (they need canvases and the user agent).
    expect(createElement).not.toHaveBeenCalled();
    expect(userAgent).not.toHaveBeenCalled();
    expect(sendBeacon).not.toHaveBeenCalled();
    expect(fetchSpy).not.toHaveBeenCalled();
    expect(xhrOpen).not.toHaveBeenCalled();
    expectNoStorageAccess();
  });
});
