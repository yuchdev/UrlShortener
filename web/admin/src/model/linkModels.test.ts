import { describe, expect, it } from 'vitest';

import { makeUrlPair } from '../test/msw/urlPairs';
import {
  hasHiddenCharacters,
  openableShortUrl,
  toDisplayText,
} from './displayText';
import { LINK_STATUS_FILTERS } from './filters';
import {
  formatPercent,
  isLinkSummary,
  isLinkTimeseries,
  isTrackingFlag,
  linkAnalyticsPath,
  parseServerTime,
  parseStatusCode,
  toSeriesPoints,
} from './linkAnalytics';
import {
  buildLinkPatch,
  draftFromUrlPair,
  isMetadataEditable,
  LINK_EDIT_LIMITS,
  parseExpiresAt,
  parseMetadata,
  parseTags,
  validateCampaignField,
} from './linkEdit';
import {
  enabledActionFor,
  isStatusRefusedForRole,
  isUrlPair,
  isValidSlug,
  linkStatusOptions,
  urlPairPath,
} from './urlPairs';

const char = (code: number) => String.fromCharCode(code);
const NOW = Date.UTC(2026, 11, 2);

describe('slug', () => {
  it.each(['abc', 'A1_-', 'a'.repeat(64), '0ab'])('accepts %s', (slug) => {
    expect(isValidSlug(slug)).toBe(true);
  });

  it.each([
    '',
    'ab',
    'a'.repeat(65),
    '-ab',
    '_ab',
    'a/b',
    'a b',
    'a.b',
    'a%2f',
    '..',
    `ab${char(0)}`,
    'abc\n',
  ])('refuses %j', (slug) => {
    expect(isValidSlug(slug)).toBe(false);
  });

  it('encodes the slug as one path segment', () => {
    expect(urlPairPath('a_b-1')).toBe('/url-pairs/a_b-1');
    expect(urlPairPath('a/b?c')).toBe('/url-pairs/a%2Fb%3Fc');
    expect(linkAnalyticsPath('abc')).toBe('/analytics/links/abc');
    expect(linkAnalyticsPath('a/b', 'events')).toBe(
      '/analytics/links/a%2Fb/events',
    );
  });
});

describe('url pair model', () => {
  it('requires expires_at (a string or null) and refuses malformed views', () => {
    const pair = makeUrlPair(1);
    expect(isUrlPair(pair)).toBe(true);
    expect(isUrlPair({ ...pair, expires_at: null })).toBe(true);
    expect(isUrlPair({ ...pair, expires_at: '2027-01-01T00:00:00Z' })).toBe(true);
    expect(isUrlPair({ ...pair, expires_at: 5 })).toBe(false);
    // The key is always sent: a view without it is not a LinkView.
    const { expires_at: _omitted, ...withoutExpiry } = pair;
    expect(_omitted).toBeNull();
    expect(isUrlPair(withoutExpiry)).toBe(false);
    expect(isUrlPair({ ...pair, expires_at: undefined })).toBe(false);
    expect(isUrlPair({ ...pair, tags: [1] })).toBe(false);
    expect(isUrlPair({ ...pair, metadata: { a: 1 } })).toBe(false);
    expect(isUrlPair({ ...pair, url: undefined })).toBe(false);
    expect(isUrlPair(null)).toBe(false);
    expect(isUrlPair([])).toBe(false);
  });

  it('derives the enable / disable action from the status', () => {
    expect(enabledActionFor('active')).toBe('disable');
    expect(enabledActionFor('expired')).toBe('disable');
    expect(enabledActionFor('disabled')).toBe('enable');
    expect(enabledActionFor('deleted')).toBeUndefined();
    expect(enabledActionFor('something-new')).toBeUndefined();
  });
});

describe('display text', () => {
  it('leaves printable text alone, markup included', () => {
    const text = '<img src=x onerror=alert(1)> é 日本 🙂';
    expect(toDisplayText(text)).toBe(text);
    expect(hasHiddenCharacters(text)).toBe(false);
  });

  it.each([
    [0x0000, '<U+0000>'],
    [0x000a, '<U+000A>'],
    [0x001b, '<U+001B>'],
    [0x007f, '<U+007F>'],
    [0x0085, '<U+0085>'],
    [0x061c, '<U+061C>'],
    [0x200b, '<U+200B>'],
    [0x200f, '<U+200F>'],
    [0x2028, '<U+2028>'],
    [0x202e, '<U+202E>'],
    [0x2066, '<U+2066>'],
    [0x2069, '<U+2069>'],
    [0xfeff, '<U+FEFF>'],
  ])('shows U+%s visibly', (code, shown) => {
    const raw = `a${char(code)}b`;
    expect(toDisplayText(raw)).toBe(`a${shown}b`);
    expect(hasHiddenCharacters(raw)).toBe(true);
  });
});

describe('openable short URL', () => {
  it.each([
    ['https://sho.rt/promo', 'promo', 'https://sho.rt/promo'],
    ['http://sho.rt/r/promo', 'promo', 'http://sho.rt/r/promo'],
    ['HTTPS://Sho.rt:8443/promo', 'promo', 'https://sho.rt:8443/promo'],
  ])('allows %s', (raw, slug, href) => {
    expect(openableShortUrl(raw, slug)).toBe(href);
  });

  it.each([
    ['javascript:alert(1)', 'promo'],
    ['data:text/html,x', 'promo'],
    ['ftp://sho.rt/promo', 'promo'],
    ['//sho.rt/promo', 'promo'],
    ['/promo', 'promo'],
    ['sho.rt/promo', 'promo'],
    ['', 'promo'],
    ['https://user:pw@sho.rt/promo', 'promo'],
    ['https://sho.rt/other', 'promo'],
    ['https://sho.rt/promo/extra', 'promo'],
    ['https://sho.rt/promo ', 'promo'],
    [`https://sho.rt/${char(0x202e)}promo`, 'promo'],
    ['java\tscript:alert(1)', 'promo'],
  ])('refuses %j', (raw, slug) => {
    expect(openableShortUrl(raw, slug)).toBeUndefined();
  });
});

describe('tags', () => {
  it('trims, drops blanks and repeats', () => {
    expect(parseTags(' a , b,,a, ')).toEqual({ ok: true, value: ['a', 'b'] });
    expect(parseTags('')).toEqual({ ok: true, value: [] });
  });

  it('enforces count, length and charset at the limits', () => {
    const many = (count: number) =>
      Array.from({ length: count }, (_, index) => `t${String(index)}`).join(',');
    expect(parseTags(many(LINK_EDIT_LIMITS.maxTags)).ok).toBe(true);
    expect(parseTags(many(LINK_EDIT_LIMITS.maxTags + 1)).ok).toBe(false);
    expect(parseTags('a'.repeat(32)).ok).toBe(true);
    expect(parseTags('a'.repeat(33)).ok).toBe(false);
    expect(parseTags('A-z_0:9').ok).toBe(true);
    for (const bad of ['a b', 'a.b', 'é', 'a/b', '<b>']) {
      expect(parseTags(bad).ok).toBe(false);
    }
  });
});

describe('metadata', () => {
  it('parses key=value lines', () => {
    expect(parseMetadata('a=1\n\n b = x=y \n')).toEqual({
      ok: true,
      value: { a: '1', b: 'x=y' },
    });
    expect(parseMetadata('')).toEqual({ ok: true, value: {} });
    expect(parseMetadata('empty=')).toEqual({ ok: true, value: { empty: '' } });
  });

  it('enforces the limits', () => {
    expect(parseMetadata('novalue').ok).toBe(false);
    expect(parseMetadata('=x').ok).toBe(false);
    expect(parseMetadata('a=1\na=2').ok).toBe(false);
    expect(parseMetadata(`${'k'.repeat(64)}=v`).ok).toBe(true);
    expect(parseMetadata(`${'k'.repeat(65)}=v`).ok).toBe(false);
    expect(parseMetadata(`k=${'v'.repeat(512)}`).ok).toBe(true);
    expect(parseMetadata(`k=${'v'.repeat(513)}`).ok).toBe(false);
    // Bytes, not characters.
    expect(parseMetadata(`k=${'é'.repeat(256)}`).ok).toBe(true);
    expect(parseMetadata(`k=${'é'.repeat(257)}`).ok).toBe(false);
    expect(parseMetadata(`k=a${char(0x202e)}b`).ok).toBe(false);
    const lines = (count: number) =>
      Array.from({ length: count }, (_, index) => `k${String(index)}=v`).join('\n');
    expect(parseMetadata(lines(50)).ok).toBe(true);
    expect(parseMetadata(lines(51)).ok).toBe(false);
  });

  it('knows which metadata the form can represent', () => {
    expect(isMetadataEditable({ a: '1', b: 'x=y' })).toBe(true);
    expect(isMetadataEditable({})).toBe(true);
    expect(isMetadataEditable({ 'a=b': '1' })).toBe(false);
    expect(isMetadataEditable({ a: 'line\nbreak' })).toBe(false);
    expect(isMetadataEditable({ a: ' padded' })).toBe(false);
  });
});

describe('campaign and expiry', () => {
  it('limits a campaign field to 128 bytes', () => {
    expect(validateCampaignField('x'.repeat(128))).toBeUndefined();
    expect(validateCampaignField('x'.repeat(129))).toBeDefined();
    expect(validateCampaignField(`a${char(7)}`)).toBeDefined();
    expect(validateCampaignField('')).toBeUndefined();
  });

  it('accepts only a strict, real, future UTC timestamp', () => {
    expect(parseExpiresAt(' 2027-01-31T00:00:00Z ', NOW)).toEqual({
      ok: true,
      value: '2027-01-31T00:00:00Z',
    });
    expect(parseExpiresAt('2027-01-31T00:00:00.5Z', NOW).ok).toBe(true);
    for (const bad of [
      '',
      '2027-01-31',
      '2027-01-31T00:00:00',
      '2027-01-31t00:00:00z',
      '2027-01-31T00:00:00+01:00',
      '2027-02-30T00:00:00Z',
      '2027-13-01T00:00:00Z',
      '2027-01-31T25:00:00Z',
      '2026-12-02T00:00:00Z',
      '2020-01-01T00:00:00Z',
    ]) {
      expect(parseExpiresAt(bad, NOW).ok).toBe(false);
    }
    expect(parseExpiresAt('2026-12-02T00:00:01Z', NOW).ok).toBe(true);
  });
});

describe('link list status options', () => {
  it('offers all / deleted only with the write permission', () => {
    expect(linkStatusOptions(true)).toEqual([
      'all',
      'disabled',
      'expired',
      'deleted',
    ]);
    expect(linkStatusOptions(false)).toEqual(['disabled', 'expired']);
  });

  it('refuses exactly the write-only values for a read-only role', () => {
    for (const status of LINK_STATUS_FILTERS) {
      expect(isStatusRefusedForRole(status, true)).toBe(false);
      expect(isStatusRefusedForRole(status, false)).toBe(
        status === 'all' || status === 'deleted',
      );
    }
    expect(isStatusRefusedForRole(undefined, false)).toBe(false);
  });
});

describe('buildLinkPatch', () => {
  const pair = makeUrlPair(1, {
    tags: ['a', 'b'],
    metadata: { k: 'v' },
    campaign: { name: 'n', source: 's' },
  });

  it('yields an empty, unsubmittable patch for an untouched draft', () => {
    const result = buildLinkPatch(pair, draftFromUrlPair(pair), NOW);
    expect(result).toEqual({ errors: {}, patch: {}, submittable: false });
  });

  it('holds only what changed and never an immutable field', () => {
    const draft = draftFromUrlPair(pair);
    const result = buildLinkPatch(pair, { ...draft, tags: 'a, b, c' }, NOW);
    expect(result.patch).toEqual({ tags: ['a', 'b', 'c'] });
    expect(result.submittable).toBe(true);

    const all = buildLinkPatch(
      pair,
      {
        tags: '',
        metadata: '',
        campaign: { ...draft.campaign, name: '', source: '' },
        expiryMode: 'clear',
        expiresAt: '',
      },
      NOW,
    );
    // This link never expires, so "clear" has nothing to remove.
    expect(all.patch).toEqual({ tags: [], metadata: {}, campaign: null });
    const expiring = { ...pair, expires_at: '2027-01-31T00:00:00Z' };
    expect(
      buildLinkPatch(
        expiring,
        { ...draftFromUrlPair(expiring), expiryMode: 'clear' },
        NOW,
      ).patch,
    ).toEqual({ expires_at: null });
    expect(Object.keys(all.patch)).not.toContain('url');
    expect(Object.keys(all.patch)).not.toContain('slug');
    expect(Object.keys(all.patch)).not.toContain('redirect_type');
    expect(Object.keys(all.patch)).not.toContain('enabled');
  });

  it('replaces the campaign with the non-empty fields', () => {
    const draft = draftFromUrlPair(pair);
    const result = buildLinkPatch(
      pair,
      { ...draft, campaign: { ...draft.campaign, medium: ' email ' } },
      NOW,
    );
    expect(result.patch).toEqual({
      campaign: { name: 'n', source: 's', medium: 'email' },
    });
  });

  it('prefills the draft with the current expiry and sends it only when it changes', () => {
    const draft = draftFromUrlPair(pair);
    expect([draft.expiryMode, draft.expiresAt]).toEqual(['keep', '']);
    const known = { ...pair, expires_at: '2027-01-31T00:00:00Z' };
    const knownDraft = draftFromUrlPair(known);
    expect([knownDraft.expiryMode, knownDraft.expiresAt]).toEqual([
      'keep',
      '2027-01-31T00:00:00Z',
    ]);
    // "Set" with the prefilled value (or the same moment written
    // differently) is no change.
    expect(
      buildLinkPatch(known, { ...knownDraft, expiryMode: 'set' }, NOW).patch,
    ).toEqual({});
    expect(
      buildLinkPatch(
        known,
        { ...draft, expiryMode: 'set', expiresAt: '2027-01-31T00:00:00.000Z' },
        NOW,
      ).patch,
    ).toEqual({});
    expect(
      buildLinkPatch(
        known,
        { ...knownDraft, expiryMode: 'set', expiresAt: '2028-01-31T00:00:00Z' },
        NOW,
      ).patch,
    ).toEqual({ expires_at: '2028-01-31T00:00:00Z' });
    // No expiry: removing it is a no-op, setting one is a change.
    expect(
      buildLinkPatch(pair, { ...draft, expiryMode: 'clear' }, NOW).patch,
    ).toEqual({});
    expect(
      buildLinkPatch(
        pair,
        { ...draft, expiryMode: 'set', expiresAt: '2027-01-31T00:00:00Z' },
        NOW,
      ).patch,
    ).toEqual({ expires_at: '2027-01-31T00:00:00Z' });
    // A link that has already expired keeps its past expiry untouched in
    // "keep" mode: only a newly set moment must lie in the future.
    const lapsed = { ...pair, expires_at: '2020-01-01T00:00:00Z' };
    expect(buildLinkPatch(lapsed, draftFromUrlPair(lapsed), NOW)).toEqual({
      errors: {},
      patch: {},
      submittable: false,
    });
    const past = buildLinkPatch(
      pair,
      { ...draft, expiryMode: 'set', expiresAt: '2020-01-01T00:00:00Z' },
      NOW,
    );
    expect(past.errors.expiresAt).toBeDefined();
    expect(past.submittable).toBe(false);
  });

  it('reports every invalid field and is not submittable', () => {
    const draft = draftFromUrlPair(pair);
    const result = buildLinkPatch(
      pair,
      {
        ...draft,
        tags: 'bad tag',
        metadata: 'oops',
        campaign: { ...draft.campaign, id: 'x'.repeat(129) },
      },
      NOW,
    );
    expect(Object.keys(result.errors).sort()).toEqual([
      'campaign.id',
      'metadata',
      'tags',
    ]);
    expect(result.submittable).toBe(false);
  });

  it('leaves metadata it cannot represent untouched', () => {
    const odd = { ...pair, metadata: { 'a=b': 'c' } };
    const result = buildLinkPatch(
      odd,
      { ...draftFromUrlPair(odd), metadata: 'whatever', tags: 'z' },
      NOW,
    );
    expect(result.patch).toEqual({ tags: ['z'] });
  });
});

describe('link analytics model', () => {
  const summary = {
    slug: 'abc',
    url: 'https://example.com',
    status: 'active',
    created_at: '2026-01-01T00:00:00Z',
    updated_at: 1_700_000_000,
    redirects: 5,
    unique_visitors: 0,
    unique_ips: 0,
    unique_fingerprints: 0,
    suspicious_pct: 0,
    last_redirect: null,
    tracking: { available: false },
  };

  it('checks a summary structurally and requires its tracking flag', () => {
    expect(isLinkSummary(summary)).toBe(true);
    expect(isLinkSummary({ ...summary, tracking: { available: true } })).toBe(true);
    expect(isLinkSummary({ ...summary, client_id_hash: 'x' })).toBe(true);
    expect(isLinkSummary({ ...summary, redirects: -1 })).toBe(false);
    expect(isLinkSummary({ ...summary, redirects: '5' })).toBe(false);
    expect(isLinkSummary({ ...summary, suspicious_pct: 101 })).toBe(false);
    expect(isLinkSummary({ ...summary, last_redirect: undefined })).toBe(false);
    expect(isLinkSummary(null)).toBe(false);
    // The route always states the flag: without a usable one the body is
    // refused instead of guessed at from the numbers.
    expect(isLinkSummary({ ...summary, tracking: {} })).toBe(false);
    expect(isLinkSummary({ ...summary, tracking: { available: 'no' } })).toBe(false);
    expect(isLinkSummary({ ...summary, tracking: undefined })).toBe(false);
    expect(
      isLinkSummary({ ...summary, tracking: undefined, unique_visitors: 9 }),
    ).toBe(false);
  });

  it('recognises a tracking flag', () => {
    expect(isTrackingFlag({ available: false })).toBe(true);
    expect(isTrackingFlag({ available: true, since: 1 })).toBe(true);
    for (const bad of [undefined, null, true, {}, { available: 1 }, []]) {
      expect(isTrackingFlag(bad)).toBe(false);
    }
  });

  it('reads server times in both forms', () => {
    expect(parseServerTime('2026-01-01T00:00:00Z')).toBe(1_767_225_600);
    expect(parseServerTime(1_767_225_600)).toBe(1_767_225_600);
    for (const bad of ['', 'soon', null, undefined, -1, 4_000_000_001, {}]) {
      expect(parseServerTime(bad)).toBeUndefined();
    }
  });

  it('checks and converts a time series', () => {
    const body = {
      buckets: [
        { bucket_start: 3600, count: 2 },
        { bucket_start: '1970-01-01T02:00:00Z', count: 0 },
      ],
    };
    expect(isLinkTimeseries(body)).toBe(true);
    expect(toSeriesPoints(body)).toEqual([
      { bucket_start: 3600, count: 2 },
      { bucket_start: 7200, count: 0 },
    ]);
    expect(isLinkTimeseries({ buckets: [{ bucket_start: 'x', count: 1 }] })).toBe(false);
    expect(isLinkTimeseries({ buckets: [{ bucket_start: 1, count: 1.5 }] })).toBe(false);
    expect(isLinkTimeseries({})).toBe(false);
  });

  it('formats percent and parses status codes', () => {
    expect(formatPercent(0)).toBe('0%');
    expect(formatPercent(12.54)).toBe('12.5%');
    expect(formatPercent(100)).toBe('100%');
    expect(parseStatusCode('404')).toBe(404);
    expect(parseStatusCode('100')).toBe(100);
    expect(parseStatusCode('599')).toBe(599);
    for (const bad of ['', '99', '600', '40', '4040', '4o4', ' 404', undefined]) {
      expect(parseStatusCode(bad)).toBeUndefined();
    }
  });
});
