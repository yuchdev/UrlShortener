import { describe, expect, it, vi } from 'vitest';

import { hasOptedOut } from './consent';
import { createTracker } from './fingerprint_client';
import type { TrackerDeps } from './fingerprint_client';
import { MAX_BODY_BYTES, utf8ByteLength } from './payload';

const CHROME_WINDOWS =
  'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36';

function fakeDeps<T extends Partial<TrackerDeps>>(overrides: T = {} as T) {
  const deps = {
    optedOut: vi.fn(() => false),
    collect: vi.fn(() =>
      Promise.resolve({
        fingerprint: '0123456789abcdef0123456789abcdef',
        browserName: 'Chrome',
        browserVersion: '120.0.0.0',
        durationMs: 37,
      }),
    ),
    clientHints: vi.fn(() => ({
      userAgent: CHROME_WINDOWS,
      maxTouchPoints: 0,
      webdriver: false,
    })),
    nowSeconds: vi.fn(() => 1733400000),
    postFingerprint: vi.fn<(body: string) => boolean>(() => true),
    postRedirectBeacon: vi.fn<(body: string) => boolean>(() => true),
    ...overrides,
  };
  return deps;
}

describe('trackFingerprint', () => {
  it('sends exactly the body the backend contract expects', async () => {
    const deps = fakeDeps();
    const outcome = await createTracker(deps).trackFingerprint('abc123');

    expect(outcome).toBe('sent');
    expect(deps.postRedirectBeacon).not.toHaveBeenCalled();
    expect(deps.postFingerprint).toHaveBeenCalledTimes(1);
    const body = deps.postFingerprint.mock.calls[0]?.[0] ?? '';
    expect(body).toBe(
      '{"slug":"abc123","provider":"thumbmark",' +
        '"fingerprint":"0123456789abcdef0123456789abcdef",' +
        '"collected_at":1733400000,"collection_duration_ms":37,' +
        '"browser_family":"Chrome","browser_major_version":"120",' +
        '"os_family":"Windows","device_class":"desktop","bot":false}',
    );
    // The handler finds "slug" and "provider" by first occurrence.
    expect(body.indexOf('"slug"')).toBe(1);
    expect(utf8ByteLength(body)).toBeLessThanOrEqual(MAX_BODY_BYTES);
  });

  it.each([
    ['Global Privacy Control', { globalPrivacyControl: true }],
    ['Do Not Track', { doNotTrack: '1' }],
  ])('collects nothing and sends nothing under %s', async (_name, signals) => {
      const deps = fakeDeps({ optedOut: vi.fn(() => hasOptedOut(signals)) });
      const tracker = createTracker(deps);

      expect(await tracker.trackFingerprint('abc123')).toBe('opted_out');
      expect(tracker.sendRedirectBeacon('abc123')).toBe('opted_out');

      expect(deps.collect).not.toHaveBeenCalled();
      expect(deps.clientHints).not.toHaveBeenCalled();
      expect(deps.postFingerprint).not.toHaveBeenCalled();
      expect(deps.postRedirectBeacon).not.toHaveBeenCalled();
  });

  it('checks the opt-out before anything else, even the slug', async () => {
    const deps = fakeDeps({ optedOut: vi.fn(() => true) });
    expect(await createTracker(deps).trackFingerprint('bad/slug!!')).toBe(
      'opted_out',
    );
  });

  it('does not collect for an invalid slug', async () => {
    const deps = fakeDeps();
    const tracker = createTracker(deps);
    expect(await tracker.trackFingerprint('bad/slug!!')).toBe('invalid_slug');
    expect(await tracker.trackFingerprint(undefined)).toBe('invalid_slug');
    expect(deps.collect).not.toHaveBeenCalled();
    expect(deps.postFingerprint).not.toHaveBeenCalled();
  });

  it('sends once per page load, also for concurrent calls', async () => {
    const deps = fakeDeps();
    const tracker = createTracker(deps);

    const outcomes = await Promise.all([
      tracker.trackFingerprint('abc123'),
      tracker.trackFingerprint('abc123'),
    ]);
    const later = await tracker.trackFingerprint('other-slug');

    expect(outcomes).toEqual(['sent', 'already_sent']);
    expect(later).toBe('already_sent');
    expect(deps.collect).toHaveBeenCalledTimes(1);
    expect(deps.postFingerprint).toHaveBeenCalledTimes(1);
  });

  it('does not try again after a failed attempt', async () => {
    const deps = fakeDeps({ postFingerprint: vi.fn(() => false) });
    const tracker = createTracker(deps);

    expect(await tracker.trackFingerprint('abc123')).toBe('not_sent');
    expect(await tracker.trackFingerprint('abc123')).toBe('already_sent');
    expect(deps.collect).toHaveBeenCalledTimes(1);
    expect(deps.postFingerprint).toHaveBeenCalledTimes(1);
  });

  it('sends nothing when collection yields no fingerprint', async () => {
    const empty = fakeDeps({ collect: vi.fn(() => Promise.resolve(null)) });
    expect(await createTracker(empty).trackFingerprint('abc123')).toBe(
      'no_fingerprint',
    );
    expect(empty.postFingerprint).not.toHaveBeenCalled();

    const unusable = fakeDeps({
      collect: vi.fn(() => Promise.resolve({ fingerprint: '' })),
    });
    expect(await createTracker(unusable).trackFingerprint('abc123')).toBe(
      'no_fingerprint',
    );
    expect(unusable.postFingerprint).not.toHaveBeenCalled();
  });

  it('never rejects when a dependency fails', async () => {
    const rejecting = fakeDeps({
      collect: vi.fn(() => Promise.reject(new Error('canvas blocked'))),
    });
    await expect(
      createTracker(rejecting).trackFingerprint('abc123'),
    ).resolves.toBe('not_sent');
    expect(rejecting.postFingerprint).not.toHaveBeenCalled();

    const throwingPost = fakeDeps({
      postFingerprint: vi.fn(() => {
        throw new Error('boom');
      }),
    });
    await expect(
      createTracker(throwingPost).trackFingerprint('abc123'),
    ).resolves.toBe('not_sent');

    const throwingConsent = fakeDeps({
      optedOut: vi.fn(() => {
        throw new Error('boom');
      }),
    });
    await expect(
      createTracker(throwingConsent).trackFingerprint('abc123'),
    ).resolves.toBe('not_sent');
    expect(throwingConsent.collect).not.toHaveBeenCalled();
  });
});

describe('sendRedirectBeacon', () => {
  it('sends exactly the identity-free beacon body, once', () => {
    const deps = fakeDeps();
    const tracker = createTracker(deps);

    expect(tracker.sendRedirectBeacon('abc123')).toBe('sent');
    expect(tracker.sendRedirectBeacon('abc123')).toBe('already_sent');

    expect(deps.postRedirectBeacon).toHaveBeenCalledTimes(1);
    expect(deps.postRedirectBeacon).toHaveBeenCalledWith(
      '{"slug":"abc123","provider":"thumbmark","collected_at":1733400000}',
    );
    expect(deps.collect).not.toHaveBeenCalled();
    expect(deps.postFingerprint).not.toHaveBeenCalled();
  });

  it('never throws and rejects an invalid slug', () => {
    const deps = fakeDeps({
      postRedirectBeacon: vi.fn(() => {
        throw new Error('boom');
      }),
    });
    const tracker = createTracker(deps);
    expect(tracker.sendRedirectBeacon('no')).toBe('invalid_slug');
    expect(tracker.sendRedirectBeacon('abc123')).toBe('not_sent');
  });
});
