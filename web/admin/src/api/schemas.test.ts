import { describe, expect, it } from 'vitest';

import {
  adminFiltersSchema,
  describeSchemaError,
  errorEnvelopeSchema,
  pageRequestSchema,
  pageResponseSchema,
  SERVER_ERROR_CODES,
  timeRangeSchema,
  z,
} from './schemas';
import { FILTER_FIELDS } from '../model/filters';
import type { PageResponse } from '../model/pagination';
import { MAX_RANGE_SECONDS } from '../model/analytics';

const itemSchema = z.object({ slug: z.string(), url: z.string() });
type Item = z.infer<typeof itemSchema>;

/** Known-good body, as `page_response` renders it. */
const GOOD_PAGE_JSON =
  '{"items":[{"slug":"abc","url":"https://example.com/"}],' +
  '"total":1,"page":1,"page_size":50}';

describe('pageResponseSchema', () => {
  it('round-trips a known-good fixture unchanged', () => {
    const parsed: PageResponse<Item> = pageResponseSchema(itemSchema).parse(
      JSON.parse(GOOD_PAGE_JSON),
    );
    expect(parsed).toEqual({
      items: [{ slug: 'abc', url: 'https://example.com/' }],
      total: 1,
      page: 1,
      page_size: 50,
    });
    expect(JSON.stringify(parsed)).toBe(GOOD_PAGE_JSON);
  });

  it('accepts an empty page', () => {
    expect(
      pageResponseSchema(itemSchema).safeParse({
        items: [],
        total: 0,
        page: 1,
        page_size: 50,
      }).success,
    ).toBe(true);
  });

  it.each([
    ['a nested pagination object', { items: [], pagination: { total: 0, page: 1, page_size: 50 } }],
    ['the raw command shape', { items: [], total: 0, offset: 0, limit: 50 }],
    ['an extra envelope field', { items: [], total: 0, page: 1, page_size: 50, next: 2 }],
    ['camelCase names', { items: [], total: 0, page: 1, pageSize: 50 }],
    ['a string total', { items: [], total: '0', page: 1, page_size: 50 }],
    ['page 0', { items: [], total: 0, page: 0, page_size: 50 }],
    ['an uncapped page_size', { items: [], total: 0, page: 1, page_size: 501 }],
    ['a negative total', { items: [], total: -1, page: 1, page_size: 50 }],
    ['items that are not an array', { items: {}, total: 0, page: 1, page_size: 50 }],
    ['a malformed item', { items: [{ slug: 1 }], total: 1, page: 1, page_size: 50 }],
    ['an error envelope', { error: { code: 'not_found', message: 'x', request_id: 'r' } }],
  ])('rejects %s', (_name, body) => {
    expect(pageResponseSchema(itemSchema).safeParse(body).success).toBe(false);
  });

  it('requires the envelope members a route declares, and only those', () => {
    const page = { items: [], total: 0, page: 1, page_size: 50 };
    const tracking = { tracking: { available: false } };
    const truncated = { truncated: true };

    const tracked = pageResponseSchema(itemSchema, ['tracking']);
    expect(tracked.safeParse({ ...page, ...tracking }).success).toBe(true);
    expect(tracked.safeParse(page).success).toBe(false);
    expect(tracked.safeParse({ ...page, tracking: {} }).success).toBe(false);
    expect(
      tracked.safeParse({ ...page, tracking: { available: 'yes' } }).success,
    ).toBe(false);
    expect(
      tracked.safeParse({ ...page, ...tracking, ...truncated }).success,
    ).toBe(false);

    const capped = pageResponseSchema(itemSchema, ['truncated']);
    expect(capped.safeParse({ ...page, ...truncated }).success).toBe(true);
    expect(capped.safeParse(page).success).toBe(false);
    expect(capped.safeParse({ ...page, truncated: 1 }).success).toBe(false);
    expect(capped.safeParse({ ...page, ...tracking }).success).toBe(false);

    // A route that declares neither still refuses both.
    const plain = pageResponseSchema(itemSchema);
    expect(plain.safeParse({ ...page, ...tracking }).success).toBe(false);
    expect(plain.safeParse({ ...page, ...truncated }).success).toBe(false);
  });

  it('describes a failure by path, without values', () => {
    const result = pageResponseSchema(itemSchema).safeParse({
      items: [{ slug: 'ok', url: 12345 }],
      total: 'many',
      page: 1,
      page_size: 50,
    });
    expect(result.success).toBe(false);
    if (!result.success) {
      const text = describeSchemaError(result.error);
      expect(text).toContain('items.0.url');
      expect(text).toContain('total');
      expect(text).not.toContain('12345');
      expect(text).not.toContain('many');
    }
  });
});

describe('pageRequestSchema', () => {
  it('accepts the wire shape and rejects out-of-range values', () => {
    expect(
      pageRequestSchema.safeParse({
        page: 2,
        page_size: 500,
        sort_by: 'created_at',
        sort_direction: 'desc',
      }).success,
    ).toBe(true);
    expect(pageRequestSchema.safeParse({ page: 1, page_size: 50 }).success).toBe(
      true,
    );
    expect(pageRequestSchema.safeParse({ page: 0, page_size: 50 }).success).toBe(
      false,
    );
    expect(
      pageRequestSchema.safeParse({ page: 1, page_size: 501 }).success,
    ).toBe(false);
    expect(
      pageRequestSchema.safeParse({
        page: 1,
        page_size: 50,
        sort_direction: 'up',
      }).success,
    ).toBe(false);
  });
});

describe('errorEnvelopeSchema', () => {
  it.each([...SERVER_ERROR_CODES])('accepts the code %s', (code) => {
    expect(
      errorEnvelopeSchema.safeParse({
        error: { code, message: 'm', request_id: 'req_1' },
      }).success,
    ).toBe(true);
  });

  it('includes the invalid-field and transport-only codes', () => {
    const codes: readonly string[] = SERVER_ERROR_CODES;
    expect(codes).toEqual(
      expect.arrayContaining([
        'invalid_request',
        'not_authenticated',
        'csrf_failed',
        'unsupported_media_type',
        'rate_limited',
      ]),
    );
    expect(codes).not.toContain('validation_error');
  });

  it.each([
    ['the superseded validation_error code', { error: { code: 'validation_error', message: 'm', request_id: 'r' } }],
    ['a missing request_id', { error: { code: 'not_found', message: 'm' } }],
    ['a missing message', { error: { code: 'not_found', request_id: 'r' } }],
    ['a flat body', { code: 'not_found', message: 'm', request_id: 'r' }],
    ['a string error', { error: 'not_found' }],
  ])('rejects %s', (_name, body) => {
    expect(errorEnvelopeSchema.safeParse(body).success).toBe(false);
  });
});

describe('timeRangeSchema', () => {
  const base = { from: 1_000_000, to: 1_086_400, bucket: 'hour', timezone: 'UTC' };

  it('accepts hour, day and week', () => {
    for (const bucket of ['hour', 'day', 'week']) {
      expect(timeRangeSchema.safeParse({ ...base, bucket }).success).toBe(true);
    }
  });

  it('rejects minute, reversed and over-long ranges', () => {
    expect(timeRangeSchema.safeParse({ ...base, bucket: 'minute' }).success).toBe(
      false,
    );
    expect(timeRangeSchema.safeParse({ ...base, from: base.to + 1 }).success).toBe(
      false,
    );
    expect(
      timeRangeSchema.safeParse({
        ...base,
        to: base.from + MAX_RANGE_SECONDS,
      }).success,
    ).toBe(true);
    expect(
      timeRangeSchema.safeParse({
        ...base,
        to: base.from + MAX_RANGE_SECONDS + 1,
      }).success,
    ).toBe(false);
  });
});

describe('adminFiltersSchema', () => {
  it('covers exactly the shared filter vocabulary', () => {
    expect(Object.keys(adminFiltersSchema.shape).sort()).toEqual(
      [...FILTER_FIELDS].sort(),
    );
  });

  it('accepts valid filters and rejects unknown or malformed ones', () => {
    expect(
      adminFiltersSchema.safeParse({
        status: 'active',
        q: 'promo',
        risk_level: 'high',
        target_domain: 'example.com',
      }).success,
    ).toBe(true);
    expect(adminFiltersSchema.safeParse({}).success).toBe(true);
    expect(adminFiltersSchema.safeParse({ bot_status: 'bot' }).success).toBe(
      false,
    );
    expect(adminFiltersSchema.safeParse({ status: 'gone' }).success).toBe(false);
    expect(adminFiltersSchema.safeParse({ ip_id: '10.0.0.1/8' }).success).toBe(
      false,
    );
  });
});
