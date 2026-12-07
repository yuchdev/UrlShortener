import { describe, expect, it } from 'vitest';

import {
  createFiltersCodec,
  FILTER_FIELDS,
  MAX_DOMAIN_LABEL_LENGTH,
  MAX_DOMAIN_LENGTH,
  MAX_FILTER_TEXT_LENGTH,
  normalizeFilters,
  normalizeFilterValue,
  parseFilterDraft,
} from './filters';
import { readRawSearch, stringifySearchRecord } from './searchParams';

describe('filter vocabulary', () => {
  it('is exactly the admin_filter_parser field set', () => {
    expect([...FILTER_FIELDS]).toEqual([
      'short_code',
      'target_domain',
      'status',
      'tag',
      'campaign',
      'q',
      'visitor_profile_id',
      'fingerprint_id',
      'ip_id',
      'referrer_domain',
      'risk_level',
    ]);
    const names: readonly string[] = FILTER_FIELDS;
    expect(names).not.toContain('bot_status');
    expect(names.some((name) => name.includes('read_full'))).toBe(false);
  });
});

// Hostname limits: a label holds at most 63 characters, a host 253.
const LABEL_63 = `a${'b'.repeat(61)}c`;
// 63 + 1 + 63 + 1 + 63 + 1 + 61 = 253 characters.
const HOST_253 = [LABEL_63, LABEL_63, LABEL_63, 'd'.repeat(61)].join('.');
// The same with a 62-character last label: every label is legal, only the
// total is one too long.
const HOST_254 = [LABEL_63, LABEL_63, LABEL_63, 'd'.repeat(62)].join('.');

describe('normalizeFilterValue', () => {
  it('builds the hostname fixtures at exactly the limits', () => {
    expect(LABEL_63).toHaveLength(MAX_DOMAIN_LABEL_LENGTH);
    expect(HOST_253).toHaveLength(MAX_DOMAIN_LENGTH);
    expect(HOST_254).toHaveLength(MAX_DOMAIN_LENGTH + 1);
  });

  it.each([
    ['status', 'active', 'active'],
    ['status', 'all', 'all'],
    ['risk_level', 'critical', 'critical'],
    ['short_code', ' abc-123_X ', 'abc-123_X'],
    ['ip_id', '42', '42'],
    ['target_domain', ' Example.COM ', 'example.com'],
    ['referrer_domain', 'news.example.org', 'news.example.org'],
    // Hostname-token boundaries: 63-character labels, 253 in total.
    ['target_domain', 'a', 'a'],
    ['target_domain', 'localhost', 'localhost'],
    ['target_domain', 'a-b.c--d.e', 'a-b.c--d.e'],
    ['target_domain', '10.0.0.1', '10.0.0.1'],
    ['target_domain', 'xn--bcher-kva.example', 'xn--bcher-kva.example'],
    ['target_domain', `${LABEL_63}.example`, `${LABEL_63}.example`],
    ['referrer_domain', LABEL_63.toUpperCase(), LABEL_63],
    ['target_domain', HOST_253, HOST_253],
    ['tag', '  spring sale  ', 'spring sale'],
    ['q', 'héllo wörld', 'héllo wörld'],
    // The limit is 128 UTF-8 bytes: 64 two-byte characters still fit.
    ['q', 'é'.repeat(64), 'é'.repeat(64)],
    ['q', 'x'.repeat(MAX_FILTER_TEXT_LENGTH), 'x'.repeat(MAX_FILTER_TEXT_LENGTH)],
  ] as const)('%s: accepts %j as %j', (field, input, expected) => {
    expect(normalizeFilterValue(field, input)).toBe(expected);
  });

  it.each([
    ['status', 'ACTIVE'],
    ['status', 'pending'],
    ['risk_level', 'extreme'],
    ['short_code', 'has space'],
    ['short_code', '../etc'],
    ['short_code', 'x'.repeat(65)],
    ['visitor_profile_id', "1' OR '1'='1"],
    ['fingerprint_id', ''],
    ['target_domain', 'http://example.com/path'],
    ['target_domain', '-bad.example'],
    ['referrer_domain', 'under_score.example'],
    ['target_domain', 'bad-.example'],
    ['target_domain', 'ok.-bad.example'],
    ['target_domain', 'ok.bad-.example'],
    ['target_domain', '.example.com'],
    ['target_domain', 'example.com.'],
    ['target_domain', 'example..com'],
    ['target_domain', '.'],
    ['target_domain', '-'],
    ['target_domain', ''],
    ['target_domain', 'example.com:8080'],
    ['target_domain', 'exa mple.com'],
    ['target_domain', 'ex%61mple.com'],
    ['target_domain', 'bücher.example'],
    ['target_domain', 'example\n.com'],
    // One over each limit: a 64-character label, 254 characters in total.
    ['target_domain', `${LABEL_63}x.example`],
    ['referrer_domain', `x${LABEL_63}`],
    ['referrer_domain', HOST_254],
    ['q', '   '],
    ['q', 'line\nbreak'],
    ['q', 'nul\u0000byte'],
    ['tag', 'x'.repeat(MAX_FILTER_TEXT_LENGTH + 1)],
    // 65 two-byte characters are 130 bytes: the server refuses them.
    ['q', 'é'.repeat(65)],
    ['q', 'del\u007fbyte'],
    ['campaign', undefined],
  ] as const)('%s: drops %j', (field, input) => {
    expect(normalizeFilterValue(field, input)).toBeUndefined();
  });
});

describe('normalizeFilters', () => {
  it('keeps only allowlisted, valid fields', () => {
    expect(
      normalizeFilters(
        {
          status: 'disabled',
          q: ' promo ',
          tag: '',
          risk_level: 'high',
          ip_id: 'bad id',
        },
        ['status', 'q', 'tag', 'ip_id'],
      ),
    ).toEqual({ status: 'disabled', q: 'promo' });
  });
});

describe('filters codec', () => {
  const codec = createFiltersCodec(['status', 'tag', 'campaign', 'q']);

  it('yields no filters for an empty or hostile URL', () => {
    expect(codec.parse({})).toEqual({});
    expect(
      codec.parse(
        readRawSearch('?status=everything&q=%00&tag=&risk_level=high', codec.keys),
      ),
    ).toEqual({});
  });

  it('ignores filters the list does not support', () => {
    expect(
      codec.parse(readRawSearch('?risk_level=high&status=expired', codec.keys)),
    ).toEqual({ status: 'expired' });
  });

  it('round-trips through a query string', () => {
    const filters = {
      status: 'deleted',
      tag: 'a&b=c',
      campaign: 'Q4 "launch"',
      q: '007',
    } as const;
    const search = stringifySearchRecord(codec.serialize(filters));
    expect(codec.parse(readRawSearch(search, codec.keys))).toEqual(filters);
  });

  it('serialises nothing for cleared filters', () => {
    expect(codec.serialize({ q: '  ', tag: undefined })).toEqual({});
  });
});

describe('parseFilterDraft', () => {
  it('accepts blank text as "no filter" for every field', () => {
    for (const field of FILTER_FIELDS) {
      expect(parseFilterDraft(field, '')).toEqual({ ok: true, value: '' });
      expect(parseFilterDraft(field, '   ')).toEqual({ ok: true, value: '' });
    }
  });

  it('returns the cleaned value of acceptable text', () => {
    expect(parseFilterDraft('q', '  promo  ')).toEqual({
      ok: true,
      value: 'promo',
    });
    expect(parseFilterDraft('short_code', ' abc_1-2 ')).toEqual({
      ok: true,
      value: 'abc_1-2',
    });
    expect(parseFilterDraft('target_domain', 'Example.COM')).toEqual({
      ok: true,
      value: 'example.com',
    });
    expect(parseFilterDraft('risk_level', 'high')).toEqual({
      ok: true,
      value: 'high',
    });
  });

  it.each([
    ['short_code', 'abc!', 'Use 1-64 letters, digits, "_" or "-" only.'],
    ['ip_id', '203.0.113.9', 'Use 1-64 letters, digits, "_" or "-" only.'],
    ['fingerprint_id', 'x'.repeat(65), 'Use 1-64 letters, digits, "_" or "-" only.'],
    [
      'target_domain',
      'https://example.com',
      'Enter a hostname such as example.com: no scheme, port, path, spaces or underscores.',
    ],
    [
      'referrer_domain',
      'bad_host.example',
      'Enter a hostname such as example.com: no scheme, port, path, spaces or underscores.',
    ],
    ['q', 'a\u0000b', 'Remove the control characters (tabs, line breaks).'],
    ['tag', 'a\tb', 'Remove the control characters (tabs, line breaks).'],
    ['campaign', 'x'.repeat(129), 'Too long: 129 bytes, the limit is 128.'],
    ['q', 'é'.repeat(65), 'Too long: 130 bytes, the limit is 128.'],
    ['status', 'bogus', 'Use one of: all, active, disabled, expired, deleted.'],
    ['risk_level', 'severe', 'Use one of: low, medium, high, critical.'],
  ] as const)('says what is wrong with %s = %j', (field, text, message) => {
    expect(parseFilterDraft(field, text)).toEqual({ ok: false, message });
    // The one rule: what a draft may not be, a filter value is not either.
    expect(normalizeFilterValue(field, text)).toBeUndefined();
  });

  it('agrees with normalizeFilterValue on everything it accepts', () => {
    const samples = ['abc', ' Abc ', 'example.com', 'high', 'active', 'a b', ''];
    for (const field of FILTER_FIELDS) {
      for (const text of samples) {
        const result = parseFilterDraft(field, text);
        expect(normalizeFilterValue(field, text)).toBe(
          result.ok && result.value !== '' ? result.value : undefined,
        );
      }
    }
  });
});
