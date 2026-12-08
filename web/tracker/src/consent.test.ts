import { describe, expect, it } from 'vitest';

import { hasOptedOut } from './consent';

describe('hasOptedOut', () => {
  it('is false when no privacy signal is set', () => {
    expect(hasOptedOut({}, {})).toBe(false);
    expect(
      hasOptedOut({ globalPrivacyControl: false, doNotTrack: '0' }, {}),
    ).toBe(false);
    expect(hasOptedOut({ doNotTrack: 'unspecified' })).toBe(false);
    expect(hasOptedOut({ doNotTrack: null })).toBe(false);
  });

  it('is true when Global Privacy Control is set', () => {
    expect(hasOptedOut({ globalPrivacyControl: true })).toBe(true);
  });

  it('is true when Do Not Track is "1"', () => {
    expect(hasOptedOut({ doNotTrack: '1' })).toBe(true);
  });

  it('honours the legacy Do Not Track spellings and locations', () => {
    expect(hasOptedOut({ doNotTrack: 'yes' })).toBe(true);
    expect(hasOptedOut({ msDoNotTrack: '1' })).toBe(true);
    expect(hasOptedOut({}, { doNotTrack: '1' })).toBe(true);
  });

  it('fails closed without a navigator', () => {
    expect(hasOptedOut(undefined)).toBe(true);
  });

  it('fails closed when a signal throws on read', () => {
    const hostile = {
      get globalPrivacyControl(): boolean {
        throw new Error('blocked');
      },
    };
    expect(hasOptedOut(hostile)).toBe(true);
  });
});
