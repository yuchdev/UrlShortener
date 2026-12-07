import { afterEach, describe, expect, it, vi } from 'vitest';

const trackFingerprint = vi.fn<(slug: unknown) => Promise<'sent'>>(() => Promise.resolve('sent' as const));
const sendRedirectBeacon = vi.fn<(slug: unknown) => 'sent'>(() => 'sent' as const);

vi.mock('./fingerprint_client', () => ({
  createTracker: () => ({ trackFingerprint, sendRedirectBeacon }),
}));

function setCurrentScript(element: Element | null): void {
  Object.defineProperty(document, 'currentScript', {
    configurable: true,
    get: () => element,
  });
}

describe('entry point', () => {
  afterEach(() => {
    if (typeof document !== 'undefined') {
      Reflect.deleteProperty(document, 'currentScript');
    }
    vi.resetModules();
    trackFingerprint.mockClear();
    sendRedirectBeacon.mockClear();
  });

  it('is safe to import without browser globals', async () => {
    vi.stubGlobal('document', undefined);
    vi.stubGlobal('HTMLScriptElement', undefined);
    await expect(import('./index')).resolves.toBeDefined();
    expect(trackFingerprint).not.toHaveBeenCalled();
  });

  it('starts nothing when imported as a module', async () => {
    const entry = await import('./index');
    expect(trackFingerprint).not.toHaveBeenCalled();
    expect(sendRedirectBeacon).not.toHaveBeenCalled();
    expect(Object.keys(entry).sort()).toEqual([
      'sendRedirectBeacon',
      'trackFingerprint',
    ]);
  });

  it('starts nothing for a script tag without data-slug', async () => {
    setCurrentScript(document.createElement('script'));
    await import('./index');
    expect(trackFingerprint).not.toHaveBeenCalled();
  });

  it('tracks once for a script tag carrying data-slug', async () => {
    const script = document.createElement('script');
    script.dataset.slug = 'abc123';
    setCurrentScript(script);
    await import('./index');
    expect(trackFingerprint).toHaveBeenCalledTimes(1);
    expect(trackFingerprint).toHaveBeenCalledWith('abc123');
    expect(sendRedirectBeacon).not.toHaveBeenCalled();
  });

  it('forwards the public functions to one shared tracker', async () => {
    const entry = await import('./index');
    await expect(entry.trackFingerprint('abc123')).resolves.toBe('sent');
    expect(entry.sendRedirectBeacon('abc123')).toBe('sent');
    expect(trackFingerprint).toHaveBeenCalledWith('abc123');
    expect(sendRedirectBeacon).toHaveBeenCalledWith('abc123');
  });
});
