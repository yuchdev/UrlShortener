import { describe, expect, it } from 'vitest';

import { FILTER_FIELDS, normalizeFilterValue } from '../../model/filters';
import type { PageResponse } from '../../model/pagination';
import { URL_PAIR_FILTER_FIELDS, type UrlPair } from '../../model/urlPairs';
import {
  ADMIN_IDENTITY,
  mockBackend,
  READ_ONLY_IDENTITY,
} from './mockBackend';
import {
  makeUrlPair,
  mockUrlPairs,
  URL_PAIR_DECLARED_FILTERS,
  urlPairsResponse,
} from './urlPairs';

/**
 * Keeps the `GET /url-pairs` mock equal to what the real admin listener
 * answered when its responses were captured (2026-12-02). The same cases
 * run against the real binary in `e2e/url-pairs-contract.spec.ts`.
 */

function ask(query: string): Response {
  return urlPairsResponse(
    new Request(`http://localhost/admin/api/v1/url-pairs${query}`),
  );
}

async function page(query: string): Promise<PageResponse<UrlPair>> {
  const response = ask(query);
  expect(response.status).toBe(200);
  return (await response.json()) as PageResponse<UrlPair>;
}

async function expectInvalid(query: string, message: string): Promise<void> {
  const response = ask(query);
  expect(response.status).toBe(400);
  const body = (await response.json()) as {
    error: { code: string; message: string };
  };
  expect(body.error.code).toBe('invalid_request');
  expect(body.error.message).toBe(message);
}

describe('url-pairs mock: envelope and paging', () => {
  it('answers 401 without a session', async () => {
    const response = ask('');
    expect(response.status).toBe(401);
    const body = (await response.json()) as { error: { code: string } };
    expect(body.error.code).toBe('not_authenticated');
  });

  it('serves the defaults: active links, page 1 of 50', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const body = await page('');
    expect(Object.keys(body)).toEqual(['items', 'total', 'page', 'page_size']);
    expect(body).toMatchObject({ total: 113, page: 1, page_size: 50 });
    expect(body.items).toHaveLength(50);
    expect(body.items.every((item) => item.status === 'active')).toBe(true);
    expect(body.items[0]?.created_at).toMatch(
      /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/,
    );
  });

  it('caps page_size above 500 instead of refusing it', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    expect(await page('?page_size=500')).toMatchObject({ page_size: 500 });
    expect(await page('?page_size=501')).toMatchObject({ page_size: 500 });
    expect(await page('?page_size=99999')).toMatchObject({ page_size: 500 });
  });

  it('answers a page past the end with no items and the real total', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    expect(await page('?page=99&page_size=4')).toEqual({
      items: [],
      total: 113,
      page: 99,
      page_size: 4,
    });
  });

  it('refuses a page whose offset exceeds 1,000,000', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    expect(await page('?page=20001')).toMatchObject({ page: 20_001 });
    await expectInvalid('?page=20002', 'page is out of range');
    expect(await page('?page=2001&page_size=500')).toMatchObject({
      page: 2_001,
    });
    await expectInvalid('?page=2002&page_size=501', 'page is out of range');
  });

  it.each([
    ['?page=0', 'page must be an integer >= 1'],
    ['?page=abc', 'page must be an integer >= 1'],
    ['?page=1.0', 'page must be an integer >= 1'],
    ['?page=', 'page must be an integer >= 1'],
    ['?page_size=0', 'page_size must be an integer >= 1'],
    ['?page_size=-1', 'page_size must be an integer >= 1'],
    ['?page_size=', 'page_size must be an integer >= 1'],
  ])('refuses %s', async (query, message) => {
    mockBackend.signIn(ADMIN_IDENTITY);
    await expectInvalid(query, message);
  });
});

describe('url-pairs mock: strict query parsing', () => {
  it.each([
    ['?evil=1', 'unknown query parameter: evil'],
    ['?Page=1', 'unknown query parameter: Page'],
    // The global time range is not a parameter of this list.
    ['?from=1&to=2', 'unknown query parameter: from'],
    ['?bucket=day', 'unknown query parameter: bucket'],
    ['?timezone=UTC', 'unknown query parameter: timezone'],
    ['?page=1&page=2', 'duplicate query parameter: page'],
    ['?page=1&', 'malformed query string'],
    ['?&page=1', 'malformed query string'],
  ])('refuses %s', async (query, message) => {
    mockBackend.signIn(ADMIN_IDENTITY);
    await expectInvalid(query, message);
  });

  it('refuses more than 32 parameters', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const many = Array.from({ length: 33 }, (_, n) => `p${String(n)}=1`);
    await expectInvalid(`?${many.join('&')}`, 'too many query parameters');
  });

  it.each([
    ['visitor_profile_id', 'x'],
    ['fingerprint_id', 'x'],
    ['ip_id', '42'],
    ['referrer_domain', 'news.example'],
    ['risk_level', 'low'],
  ])('refuses the shared filter this route does not declare: %s', async (name, value) => {
    mockBackend.signIn(ADMIN_IDENTITY);
    await expectInvalid(
      `?${name}=${value}`,
      `unknown query parameter: ${name}`,
    );
  });

  it('declares exactly six filters, and the page only uses declared ones', () => {
    expect([...URL_PAIR_DECLARED_FILTERS].sort()).toEqual(
      ['campaign', 'q', 'short_code', 'status', 'tag', 'target_domain'],
    );
    const declared: readonly string[] = URL_PAIR_DECLARED_FILTERS;
    for (const field of URL_PAIR_FILTER_FIELDS) {
      expect(declared).toContain(field);
    }
    // Five names of the shared vocabulary are undeclared here.
    expect(
      FILTER_FIELDS.filter((field) => !declared.includes(field)),
    ).toHaveLength(5);
  });
});

describe('url-pairs mock: request budget', () => {
  it('answers 429 rate_limited in the common envelope while over budget', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockBackend.rateLimitReads();
    for (const query of ['', '?page=2', '?evil=1']) {
      const response = ask(query);
      expect(response.status).toBe(429);
      const body = (await response.json()) as {
        error: { code: string; message: string; request_id: string };
      };
      expect(Object.keys(body)).toEqual(['error']);
      expect(Object.keys(body.error).sort()).toEqual(
        ['code', 'message', 'request_id'],
      );
      expect(body.error.code).toBe('rate_limited');
      expect(body.error.request_id).toBe(response.headers.get('X-Request-Id'));
    }
    mockBackend.rateLimitReads(0);
    expect(await page('')).toMatchObject({ total: 113 });
  });

  it('refuses exactly the requested number of requests', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockBackend.rateLimitReads(2);
    expect(ask('').status).toBe(429);
    expect(ask('').status).toBe(429);
    expect(await page('')).toMatchObject({ total: 113 });
  });

  it('checks the session first: an anonymous request is 401 and spends nothing', () => {
    mockBackend.rateLimitReads(1);
    expect(ask('').status).toBe(401);
    mockBackend.signIn(ADMIN_IDENTITY);
    expect(ask('').status).toBe(429);
    expect(ask('').status).toBe(200);
  });
});

describe('url-pairs mock: sorting', () => {
  it.each([
    ['?sort_by=slug', 'sort_by and sort_direction must be supplied together'],
    [
      '?sort_direction=asc',
      'sort_by and sort_direction must be supplied together',
    ],
    ['?sort_by=evil&sort_direction=asc', 'invalid sort_by'],
    ['?sort_by=slug&sort_direction=up', 'sort_direction must be asc or desc'],
  ])('refuses %s', async (query, message) => {
    mockBackend.signIn(ADMIN_IDENTITY);
    await expectInvalid(query, message);
  });

  it('sorts by each allowlisted field in both directions', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const first = async (query: string) =>
      (await page(`?page_size=1&${query}`)).items[0]?.slug;
    expect(await first('sort_by=slug&sort_direction=asc')).toBe('link-001');
    expect(await first('sort_by=slug&sort_direction=desc')).toBe('link-113');
    expect(await first('sort_by=created_at&sort_direction=asc')).toBe(
      'link-001',
    );
    expect(await first('sort_by=created_at&sort_direction=desc')).toBe(
      'link-113',
    );
    expect(await first('sort_by=updated_at&sort_direction=asc')).toBe(
      'link-113',
    );
    expect(await first('sort_by=updated_at&sort_direction=desc')).toBe(
      'link-001',
    );
  });
});

describe('url-pairs mock: filters', () => {
  it('filters by status; all and deleted need the write permission', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    expect(await page('?status=active')).toMatchObject({ total: 113 });
    expect(await page('?status=disabled')).toMatchObject({ total: 5 });
    expect(await page('?status=expired')).toMatchObject({ total: 1 });
    expect(await page('?status=deleted')).toMatchObject({ total: 1 });
    expect(await page('?status=all')).toMatchObject({ total: 120 });
    await expectInvalid('?status=bogus', 'status: not_in_enum');
    await expectInvalid('?status=ACTIVE', 'status: not_in_enum');
    await expectInvalid('?status=', 'status: not_in_enum');

    mockBackend.signIn(READ_ONLY_IDENTITY);
    expect(await page('?status=disabled')).toMatchObject({ total: 5 });
    for (const status of ['all', 'deleted']) {
      const response = ask(`?status=${status}`);
      expect(response.status).toBe(403);
      const body = (await response.json()) as {
        error: { code: string; message: string };
      };
      expect(body.error.code).toBe('not_authorized');
      expect(body.error.message).toBe('permission denied');
    }
  });

  it('carries expires_at on every item: a string or null', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const all = await page('?status=all&page_size=500');
    expect(all.items).toHaveLength(120);
    for (const item of all.items) {
      expect('expires_at' in item).toBe(true);
      expect(
        item.expires_at === null || typeof item.expires_at === 'string',
      ).toBe(true);
    }
    // The expired link is the one whose expiry lies in the past.
    const expired = all.items.filter((item) => item.status === 'expired');
    expect(expired.map((item) => item.expires_at)).toEqual([
      '2025-06-01T00:00:00Z',
    ]);
  });

  it('matches q case-insensitively on slug or target, tag and campaign exactly', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    mockUrlPairs.seed([
      makeUrlPair(1, { tags: ['odd'], campaign: { name: 'big sale' } }),
      makeUrlPair(2, { tags: ['even'], url: 'https://beta.example.org/a+b' }),
    ]);
    expect(await page('?q=LINK-00')).toMatchObject({ total: 2 });
    expect(await page('?q=beta.example')).toMatchObject({ total: 1 });
    expect(await page('?q=nomatch')).toMatchObject({ total: 0, items: [] });
    // An empty q is no filter; values are not trimmed.
    expect(await page('?q=')).toMatchObject({ total: 2 });
    expect(await page('?q=%20link%20')).toMatchObject({ total: 0 });
    // `+` is a space, `%2B` a plus sign.
    expect(await page('?q=a%2Bb')).toMatchObject({ total: 1 });
    expect(await page('?q=a+b')).toMatchObject({ total: 0 });
    expect(await page('?campaign=big+sale')).toMatchObject({ total: 1 });
    expect(await page('?campaign=BIG+SALE')).toMatchObject({ total: 0 });
    expect(await page('?tag=odd')).toMatchObject({ total: 1 });
    expect(await page('?tag=ODD')).toMatchObject({ total: 0 });
    expect(await page('?tag=')).toMatchObject({ total: 0 });
  });

  it('folds short_code and target_domain into q', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    expect(await page('?short_code=link-003')).toMatchObject({ total: 1 });
    expect(await page('?short_code=LINK-003')).toMatchObject({ total: 1 });
    expect(await page('?target_domain=EXAMPLE.com')).toMatchObject({
      total: 113,
    });
    await expectInvalid('?short_code=bad%20code', 'short_code is malformed');
    for (const query of [
      '?q=a&short_code=link-001',
      '?q=&short_code=link-001',
      '?short_code=link-001&target_domain=example.com',
    ]) {
      await expectInvalid(
        query,
        'q has mutually exclusive filter sources',
      );
    }
  });

  it('accepts target_domain only as a hostname token', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const label63 = `a${'b'.repeat(61)}c`;
    const host253 = [label63, label63, label63, 'd'.repeat(61)].join('.');
    const host254 = [label63, label63, label63, 'd'.repeat(62)].join('.');
    expect(host253).toHaveLength(253);

    const accepted = [
      'example.com',
      'EXAMPLE.com',
      'a',
      'a-b.c--d.e',
      '10.0.0.1',
      `${label63}.example`,
      host253,
    ];
    for (const host of accepted) {
      expect(ask(`?target_domain=${host}`).status).toBe(200);
      // Whatever the mock accepts, the model sends (lower-cased).
      expect(normalizeFilterValue('target_domain', host)).toBe(
        host.toLowerCase(),
      );
    }

    const refused = [
      '',
      '-bad.example',
      'bad-.example',
      'ok.-bad.example',
      'ok.bad-.example',
      '.example.com',
      'example.com.',
      'example..com',
      'under_score.example',
      'example.com:8080',
      'example.com/path',
      'exa mple.com',
      'bücher.example',
      `${label63}x.example`,
      host254,
    ];
    for (const host of refused) {
      await expectInvalid(
        `?target_domain=${encodeURIComponent(host)}`,
        'target_domain is malformed',
      );
      // ...and the model never lets such a value reach a request.
      expect(normalizeFilterValue('target_domain', host)).toBeUndefined();
    }
  });

  it('limits free text to 128 UTF-8 bytes without control bytes', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);
    const e = encodeURIComponent('é');
    expect(await page(`?q=${'x'.repeat(128)}`)).toMatchObject({ total: 0 });
    expect(await page(`?q=${e.repeat(64)}`)).toMatchObject({ total: 0 });
    await expectInvalid(`?q=${'x'.repeat(129)}`, 'q is malformed');
    await expectInvalid(`?q=${e.repeat(65)}`, 'q is malformed');
    await expectInvalid('?q=a%01b', 'q is malformed');
    await expectInvalid('?q=a%7Fb', 'q is malformed');
    await expectInvalid(`?tag=${'x'.repeat(129)}`, 'tag is malformed');
    await expectInvalid(
      `?campaign=${'x'.repeat(129)}`,
      'campaign is malformed',
    );
  });
});
