import { describe, expect, it } from 'vitest';

import {
  clampPage,
  clampPageSize,
  createPaginationCodec,
  DEFAULT_PAGE_SIZE,
  LINK_SORT_FIELDS,
  MAX_OFFSET,
  MAX_PAGE,
  MAX_PAGE_SIZE,
  maxPageFor,
  normalizePageRequest,
  pageCount,
  type PaginationConfig,
  type LinkSortField,
} from './pagination';
import {
  parseEnumParam,
  parseIntegerParam,
  parseSearchString,
  readRawSearch,
  stringifySearchRecord,
  MAX_SEARCH_VALUE_LENGTH,
} from './searchParams';

const CONFIG: PaginationConfig<LinkSortField> = {
  sortFields: LINK_SORT_FIELDS,
  defaultSortBy: 'created_at',
};
const codec = createPaginationCodec(CONFIG);

const DEFAULTS = {
  page: 1,
  page_size: 50,
  sort_by: 'created_at',
  sort_direction: 'desc',
};

function parse(search: string) {
  return codec.parse(readRawSearch(search, codec.keys));
}

describe('search param primitives', () => {
  it('parses flat strings without guessing types', () => {
    expect(parseSearchString('?q=1e5&page=2&flag=true&q=second')).toEqual({
      q: '1e5',
      page: '2',
      flag: 'true',
    });
    expect(parseSearchString('')).toEqual({});
  });

  it('stringifies scalars and omits empty values', () => {
    expect(
      stringifySearchRecord({
        a: 'x y',
        b: 2,
        c: undefined,
        d: null,
        e: '',
        f: { nested: 1 },
        g: false,
      }),
    ).toBe('?a=x+y&b=2&g=false');
    expect(stringifySearchRecord({})).toBe('');
  });

  it('round-trips awkward text', () => {
    for (const text of ['a&b=c', '"q"', '100%', 'ü ñ', '1e5', '007']) {
      expect(parseSearchString(stringifySearchRecord({ text })).text).toBe(
        text,
      );
    }
  });

  it('reads only the requested keys and drops oversized values', () => {
    const long = 'x'.repeat(MAX_SEARCH_VALUE_LENGTH + 1);
    expect(readRawSearch(`?a=1&b=2&c=${long}`, ['a', 'c', 'missing'])).toEqual(
      { a: '1' },
    );
  });

  it.each([
    ['0', 0],
    ['42', 42],
    ['007', 7],
  ])('parseIntegerParam(%j) -> %j', (text, value) => {
    expect(parseIntegerParam(text)).toBe(value);
  });

  it.each([undefined, '', ' 1', '-1', '+1', '1.5', '1e3', '0x10', 'abc', '9'.repeat(16)])(
    'parseIntegerParam(%j) is undefined',
    (text) => {
      expect(parseIntegerParam(text)).toBeUndefined();
    },
  );

  it('parseEnumParam accepts members only', () => {
    expect(parseEnumParam('asc', ['asc', 'desc'] as const)).toBe('asc');
    expect(parseEnumParam('ASC', ['asc', 'desc'] as const)).toBeUndefined();
    expect(parseEnumParam(undefined, ['asc', 'desc'] as const)).toBeUndefined();
  });
});

describe('pagination helpers', () => {
  it('clamps pages into 1..MAX_PAGE', () => {
    expect(clampPage(0)).toBe(1);
    expect(clampPage(-5)).toBe(1);
    expect(clampPage(3.9)).toBe(3);
    expect(clampPage(Number.NaN)).toBe(1);
    expect(clampPage(Number.POSITIVE_INFINITY)).toBe(1);
    expect(clampPage(MAX_PAGE + 1)).toBe(MAX_PAGE);
  });

  it('bounds the page by the server offset cap', () => {
    // As captured from the real listener: offset 1,000,000 is served,
    // anything beyond is `invalid_request` ("page is out of range").
    expect(maxPageFor(50)).toBe(20_001);
    expect(maxPageFor(500)).toBe(2_001);
    expect(maxPageFor(1)).toBe(MAX_PAGE);
    expect(maxPageFor(0)).toBe(1);
    for (const size of [1, 25, 50, 333, 500]) {
      expect((maxPageFor(size) - 1) * size).toBeLessThanOrEqual(MAX_OFFSET);
    }
  });

  it('clamps page sizes into 1..500', () => {
    expect(clampPageSize(0)).toBe(1);
    expect(clampPageSize(501)).toBe(MAX_PAGE_SIZE);
    expect(clampPageSize(500)).toBe(500);
    expect(clampPageSize(Number.NaN)).toBe(DEFAULT_PAGE_SIZE);
    expect(clampPageSize(Number.NaN, 25)).toBe(25);
  });

  it('computes the page count', () => {
    expect(pageCount(0, 50)).toBe(1);
    expect(pageCount(50, 50)).toBe(1);
    expect(pageCount(51, 50)).toBe(2);
    expect(pageCount(10, 0)).toBe(1);
  });

  it('normalises a request against the list config', () => {
    expect(normalizePageRequest({}, CONFIG)).toEqual(DEFAULTS);
    expect(
      normalizePageRequest(
        { page: 3, page_size: 9999, sort_by: 'slug', sort_direction: 'asc' },
        CONFIG,
      ),
    ).toEqual({ page: 3, page_size: 500, sort_by: 'slug', sort_direction: 'asc' });
  });

  it('omits sorting when the list has no default and none is requested', () => {
    expect(
      normalizePageRequest(
        { sort_direction: 'asc' },
        { sortFields: ['a', 'b'] as const },
      ),
    ).toEqual({ page: 1, page_size: 50 });
  });

  it('honours per-list defaults', () => {
    expect(
      normalizePageRequest(
        {},
        {
          sortFields: ['a'] as const,
          defaultSortBy: 'a',
          defaultSortDirection: 'asc',
          defaultPageSize: 25,
        },
      ),
    ).toEqual({ page: 1, page_size: 25, sort_by: 'a', sort_direction: 'asc' });
  });
});

describe('pagination codec', () => {
  it('yields defaults for an empty URL', () => {
    expect(parse('')).toEqual(DEFAULTS);
  });

  it('reads valid values', () => {
    expect(
      parse('?page=4&page_size=100&sort_by=slug&sort_direction=asc'),
    ).toEqual({ page: 4, page_size: 100, sort_by: 'slug', sort_direction: 'asc' });
  });

  it.each([
    ['?page=0', { page: 1 }],
    ['?page=-2', { page: 1 }],
    ['?page=abc', { page: 1 }],
    ['?page=2.5', { page: 1 }],
    ['?page=1e3', { page: 1 }],
    // (page - 1) * page_size may not exceed the server's offset cap.
    ['?page=99999999', { page: 20_001 }],
    ['?page=20001', { page: 20_001 }],
    ['?page=20002', { page: 20_001 }],
    ['?page=5000&page_size=500', { page: 2_001, page_size: 500 }],
    ['?page=99999999&page_size=1', { page: MAX_PAGE, page_size: 1 }],
    ['?page_size=0', { page_size: 1 }],
    ['?page_size=501', { page_size: 500 }],
    ['?page_size=100000', { page_size: 500 }],
    ['?page_size=lots', { page_size: 50 }],
    ['?page_size=', { page_size: 50 }],
  ])('repairs %s', (search, expected) => {
    expect(parse(search)).toEqual({ ...DEFAULTS, ...expected });
  });

  it('ignores a sort field outside the allowlist, and its direction', () => {
    expect(parse('?sort_by=password_hash&sort_direction=asc')).toEqual(DEFAULTS);
    expect(parse("?sort_by=slug;DROP TABLE links")).toEqual(DEFAULTS);
  });

  it('falls back to the default direction for an unknown one', () => {
    expect(parse('?sort_by=slug&sort_direction=sideways')).toEqual({
      ...DEFAULTS,
      sort_by: 'slug',
    });
  });

  it('serialises only non-default values', () => {
    expect(codec.serialize(parse(''))).toEqual({});
    expect(codec.serialize({ ...parse(''), page: 2 })).toEqual({ page: 2 });
    expect(
      codec.serialize({
        page: 1,
        page_size: 25,
        sort_by: 'slug',
        sort_direction: 'desc',
      }),
    ).toEqual({ page_size: 25, sort_by: 'slug', sort_direction: 'desc' });
    expect(
      codec.serialize({ ...parse(''), sort_direction: 'asc' }),
    ).toEqual({ sort_direction: 'asc' });
  });

  it('clamps on the way out too', () => {
    expect(
      codec.serialize({ page: -1, page_size: 5000, sort_by: 'created_at' }),
    ).toEqual({ page_size: 500 });
  });

  it('round-trips through a query string', () => {
    const states = [
      parse(''),
      parse('?page=7&page_size=250&sort_by=updated_at&sort_direction=asc'),
      parse('?sort_by=slug'),
      parse('?page=3'),
    ];
    for (const state of states) {
      const search = stringifySearchRecord(codec.serialize(state));
      expect(parse(search)).toEqual(state);
    }
  });

  it('supports a key prefix for a second table', () => {
    const prefixed = createPaginationCodec({ ...CONFIG, prefix: 'ev_' });
    expect(prefixed.keys).toEqual([
      'ev_page',
      'ev_page_size',
      'ev_sort_by',
      'ev_sort_direction',
    ]);
    expect(
      prefixed.parse(readRawSearch('?page=9&ev_page=2', prefixed.keys)),
    ).toEqual({ ...DEFAULTS, page: 2 });
    expect(prefixed.serialize({ ...DEFAULTS, page: 2, sort_by: 'slug', sort_direction: 'desc' })).toEqual({
      ev_page: 2,
      ev_sort_by: 'slug',
      ev_sort_direction: 'desc',
    });
  });
});
