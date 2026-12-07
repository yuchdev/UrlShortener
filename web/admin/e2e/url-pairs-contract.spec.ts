import type { APIRequestContext, APIResponse } from '@playwright/test';

import { API, appUrl, backend, SKIP_DESCRIPTION } from './env';
import { expect, SKIP_SUITE, test } from './fixtures';
import {
  ACTIVE_COUNT,
  ACTIVE_SLUGS,
  activeSlugs,
  ALL_LINKS,
  ALPHA_HOST,
  BETA_HOST,
  DELETED_LINK,
  DISABLED_LINK,
  EXPIRED_LINK,
  PAST_EXPIRY,
  SEED_CAMPAIGN,
  TOUCHED_SLUG,
} from './seed';

/**
 * `GET /admin/api/v1/url-pairs` (-> `link.list`) as the REAL admin listener
 * answers it, pinned against the ruled wire format (plan.md C3/C4).
 *
 * `src/model/urlPairs.ts`, `src/model/pagination.ts`, `src/model/filters.ts`
 * and the MSW mock `src/test/msw/urlPairs.ts` (with its own
 * `urlPairs.test.ts`) assume exactly these statuses, messages and shapes;
 * if one of these tests fails, the frontend and its mock no longer describe
 * the backend.
 *
 * No browser: plain HTTP with one signed-in request context for the file
 * (a single login, to spare the shared login throttle).
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const LIST = `${API}/url-pairs`;
const ISO_SECONDS_Z = /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/;

interface Item {
  id: string;
  slug: string;
  url: string;
  short_url: string;
  created_at: string;
  updated_at: string;
  expires_at: string | null;
  status: string;
  redirect_type: string;
  tags: string[];
  metadata: Record<string, string>;
  campaign: Record<string, string> | null;
  stats: {
    total_redirects: number;
    redirects_24h: number;
    redirects_7d: number;
    last_accessed_at: string | null;
  };
}

interface Page {
  items: Item[];
  total: number;
  page: number;
  page_size: number;
}

let api: APIRequestContext;

test.beforeAll(async ({ playwright }) => {
  const { username, passphrase } = backend();
  api = await playwright.request.newContext();
  const login = await api.post(appUrl(`${API}/auth/login`), {
    headers: { 'Content-Type': 'application/json' },
    data: { username, password: passphrase },
  });
  expect(login.status()).toBe(200);
});

test.afterAll(async () => {
  await api.dispose();
});

/** `GET`s the list with a raw (already encoded) query string. */
function get(query = ''): Promise<APIResponse> {
  return api.get(appUrl(`${LIST}${query === '' ? '' : `?${query}`}`));
}

async function list(query = ''): Promise<Page> {
  const response = await get(query);
  expect(response.status(), `GET ${LIST}?${query}`).toBe(200);
  const body = (await response.json()) as Page;
  // Exactly the ruled envelope, in this order.
  expect(Object.keys(body)).toEqual(['items', 'total', 'page', 'page_size']);
  return body;
}

function slugs(page: Page): string[] {
  return page.items.map((item) => item.slug);
}

/** Asserts `400 invalid_request` in the common envelope (C4). */
async function expectInvalid(query: string, message: string): Promise<void> {
  const response = await get(query);
  expect(response.status(), `GET ${LIST}?${query}`).toBe(400);
  expect(response.headers()['content-type']).toContain('application/json');
  expect(response.headers()['cache-control']).toBe('no-store');
  const body = (await response.json()) as {
    error: { code: string; message: string; request_id: string };
  };
  expect(Object.keys(body)).toEqual(['error']);
  expect(Object.keys(body.error).sort()).toEqual([
    'code',
    'message',
    'request_id',
  ]);
  expect(body.error.code).toBe('invalid_request');
  expect(body.error.message).toBe(message);
  expect(response.headers()['x-request-id']).toBe(body.error.request_id);
}

test.describe('url-pairs: envelope and item shape', () => {
  test('anonymous is 401 not_authenticated', async ({ request }) => {
    const response = await request.get(appUrl(LIST));
    expect(response.status()).toBe(401);
    const body = (await response.json()) as { error: { code: string } };
    expect(body.error.code).toBe('not_authenticated');
    expect(response.headers()['cache-control']).toBe('no-store');
  });

  test('default list: active links, page 1 of 50, hardened headers', async () => {
    const response = await get();
    expect(response.status()).toBe(200);
    const headers = response.headers();
    expect(headers['content-type']).toContain('application/json');
    expect(headers['cache-control']).toBe('no-store');
    expect(headers['x-content-type-options']).toBe('nosniff');
    expect(headers['x-frame-options']).toBe('DENY');
    expect(headers['referrer-policy']).toBe('no-referrer');
    expect(headers['x-request-id']).not.toBe('');

    const body = (await response.json()) as Page;
    expect(Object.keys(body)).toEqual(['items', 'total', 'page', 'page_size']);
    expect(body.total).toBe(ACTIVE_COUNT);
    expect(body.page).toBe(1);
    expect(body.page_size).toBe(50);
    // An omitted `status` is the command default: active links only.
    expect(slugs(body).sort()).toEqual([...ACTIVE_SLUGS]);
    expect(body.items.every((item) => item.status === 'active')).toBe(true);
  });

  test('items are LinkView objects with the documented keys and types', async () => {
    const body = await list('status=all&sort_by=slug&sort_direction=asc');
    expect(body.total).toBe(ALL_LINKS.length);
    for (const item of body.items) {
      expect(Object.keys(item)).toEqual([
        'id',
        'slug',
        'url',
        'short_url',
        'created_at',
        'updated_at',
        'expires_at',
        'status',
        'redirect_type',
        'tags',
        'metadata',
        'campaign',
        'stats',
      ]);
      expect(item.id).not.toBe('');
      expect(item.short_url.endsWith(`/${item.slug}`)).toBe(true);
      // ISO-8601, UTC, second precision.
      expect(item.created_at).toMatch(ISO_SECONDS_Z);
      expect(item.updated_at).toMatch(ISO_SECONDS_Z);
      expect(['active', 'disabled', 'expired', 'deleted']).toContain(
        item.status,
      );
      expect(item.redirect_type).toBe('temporary');
      expect(Array.isArray(item.tags)).toBe(true);
      expect(typeof item.metadata).toBe('object');
      expect(Object.keys(item.stats)).toEqual([
        'total_redirects',
        'redirects_24h',
        'redirects_7d',
        'last_accessed_at',
      ]);
      expect(item.stats.total_redirects).toBe(0);
      // Never redirected: null, not an empty string or a missing key.
      expect(item.stats.last_accessed_at).toBeNull();
    }

    const bySlug = new Map(body.items.map((item) => [item.slug, item]));
    for (const seeded of ALL_LINKS) {
      const item = bySlug.get(seeded.slug);
      expect(item?.url).toBe(seeded.url);
      expect(item?.status).toBe(seeded.status);
      // Always present: the expiry it was created with, or `null`.
      expect(item?.expires_at).toBe(
        seeded.status === 'expired' ? PAST_EXPIRY : null,
      );
      expect(item?.tags).toEqual(seeded.tags);
      // No campaign is `null`; a campaign holds only the fields it was given.
      expect(item?.campaign).toEqual(
        seeded.campaign === undefined
          ? null
          : { name: seeded.campaign, source: 'e2e' },
      );
    }
    expect(bySlug.get(TOUCHED_SLUG)?.metadata).toEqual({ owner: 'e2e' });
    expect(bySlug.get('e2e-01')?.metadata).toEqual({});
  });
});

test.describe('url-pairs: sorting', () => {
  const ascending = [...ACTIVE_SLUGS];
  const descending = [...ACTIVE_SLUGS].reverse();
  const older = activeSlugs((link) => link.batch === 1);
  const newer = activeSlugs((link) => link.batch === 2);

  test('slug, both directions', async () => {
    expect(slugs(await list('sort_by=slug&sort_direction=asc'))).toEqual(
      ascending,
    );
    expect(slugs(await list('sort_by=slug&sort_direction=desc'))).toEqual(
      descending,
    );
  });

  test('created_at, both directions; the default is created_at desc', async () => {
    const asc = slugs(await list('sort_by=created_at&sort_direction=asc'));
    expect(asc.slice(0, older.length).sort()).toEqual(older);
    expect(asc.slice(older.length).sort()).toEqual(newer);

    const desc = slugs(await list('sort_by=created_at&sort_direction=desc'));
    expect(desc.slice(0, newer.length).sort()).toEqual(newer);
    expect(desc.slice(newer.length).sort()).toEqual(older);

    expect(slugs(await list())).toEqual(desc);
  });

  test('updated_at, both directions', async () => {
    // Batch 2 also updated one batch-1 link.
    const recent = [...newer, TOUCHED_SLUG].sort();
    const stale = older.filter((slug) => slug !== TOUCHED_SLUG);

    const desc = slugs(await list('sort_by=updated_at&sort_direction=desc'));
    expect(desc.slice(0, recent.length).sort()).toEqual(recent);
    expect(desc.slice(recent.length).sort()).toEqual(stale);

    const asc = slugs(await list('sort_by=updated_at&sort_direction=asc'));
    expect(asc.slice(0, stale.length).sort()).toEqual(stale);
    expect(asc.slice(stale.length).sort()).toEqual(recent);
  });

  test('sort_by and sort_direction are both-or-neither and allowlisted', async () => {
    const together = 'sort_by and sort_direction must be supplied together';
    await expectInvalid('sort_by=slug', together);
    await expectInvalid('sort_direction=asc', together);
    await expectInvalid('sort_by=evil&sort_direction=asc', 'invalid sort_by');
    await expectInvalid(
      'sort_by=slug&sort_direction=up',
      'sort_direction must be asc or desc',
    );
  });
});

test.describe('url-pairs: pagination', () => {
  const sorted = 'sort_by=slug&sort_direction=asc';

  test('page and page_size are echoed; the last page is partial', async () => {
    const second = await list(`page=2&page_size=5&${sorted}`);
    expect(second).toMatchObject({ total: ACTIVE_COUNT, page: 2, page_size: 5 });
    expect(slugs(second)).toEqual(ACTIVE_SLUGS.slice(5, 10));

    const last = await list(`page=3&page_size=5&${sorted}`);
    expect(last).toMatchObject({ total: ACTIVE_COUNT, page: 3, page_size: 5 });
    expect(slugs(last)).toEqual(ACTIVE_SLUGS.slice(10));
  });

  test('a page beyond the end is 200 with no items and the real total', async () => {
    expect(await list('page=99&page_size=5')).toEqual({
      items: [],
      total: ACTIVE_COUNT,
      page: 99,
      page_size: 5,
    });
  });

  test('page_size above 500 is capped to 500, not refused', async () => {
    expect(await list('page_size=500')).toMatchObject({ page_size: 500 });
    expect(await list('page_size=501')).toMatchObject({
      page_size: 500,
      total: ACTIVE_COUNT,
    });
  });

  test('page and page_size must be integers >= 1', async () => {
    for (const value of ['0', 'abc', '1.0', '-1', '']) {
      await expectInvalid(`page=${value}`, 'page must be an integer >= 1');
      await expectInvalid(
        `page_size=${value}`,
        'page_size must be an integer >= 1',
      );
    }
  });

  test('the derived offset is capped at 1,000,000', async () => {
    // What `maxPageFor` in src/model/pagination.ts relies on.
    expect(await list('page=20001&page_size=50')).toMatchObject({
      items: [],
      page: 20_001,
    });
    await expectInvalid('page=20002&page_size=50', 'page is out of range');
    expect(await list('page=2001&page_size=500')).toMatchObject({
      page: 2_001,
    });
    await expectInvalid('page=2002&page_size=500', 'page is out of range');
    expect(await list('page=1000000&page_size=1')).toMatchObject({
      page: 1_000_000,
    });
  });
});

test.describe('url-pairs: filters', () => {
  const sorted = 'sort_by=slug&sort_direction=asc';

  test('status selects one lifecycle state; all needs the admin role', async () => {
    expect(slugs(await list(`status=active&${sorted}`))).toEqual([
      ...ACTIVE_SLUGS,
    ]);
    expect(slugs(await list('status=disabled'))).toEqual([DISABLED_LINK.slug]);
    expect(slugs(await list('status=expired'))).toEqual([EXPIRED_LINK.slug]);
    expect(slugs(await list('status=deleted'))).toEqual([DELETED_LINK.slug]);
    expect(slugs(await list(`status=all&${sorted}`))).toEqual(
      ALL_LINKS.map((link) => link.slug).sort(),
    );
    for (const value of ['bogus', 'ACTIVE', '']) {
      await expectInvalid(`status=${value}`, 'status: not_in_enum');
    }
  });

  test('tag and campaign match exactly', async () => {
    expect(slugs(await list(`tag=odd&${sorted}`))).toEqual(
      activeSlugs((link) => link.tags.includes('odd')),
    );
    expect(await list('tag=ODD')).toMatchObject({ total: 0, items: [] });
    expect(slugs(await list(`campaign=${SEED_CAMPAIGN}&${sorted}`))).toEqual(
      activeSlugs((link) => link.campaign === SEED_CAMPAIGN),
    );
    expect(await list('campaign=SPRING')).toMatchObject({ total: 0 });
  });

  test('q is a case-insensitive substring of slug or target', async () => {
    const alpha = activeSlugs((link) => link.url.includes(ALPHA_HOST));
    expect(slugs(await list(`q=alpha&${sorted}`))).toEqual(alpha);
    expect(slugs(await list(`q=ALPHA.example&${sorted}`))).toEqual(alpha);
    expect(slugs(await list(`q=E2E-0&${sorted}`))).toEqual(
      ACTIVE_SLUGS.slice(0, 9),
    );
    expect(await list('q=zzz-no-such-link')).toEqual({
      items: [],
      total: 0,
      page: 1,
      page_size: 50,
    });
    // An empty q is no filter; the value is not trimmed; `+` is a space.
    expect(await list('q=')).toMatchObject({ total: ACTIVE_COUNT });
    expect(await list('q=%20alpha%20')).toMatchObject({ total: 0 });
    expect(await list('q=landing%2F01')).toMatchObject({ total: 1 });
    expect(await list('q=landing+01')).toMatchObject({ total: 0 });
  });

  test('short_code and target_domain fold into q, one of the three at most', async () => {
    expect(slugs(await list('short_code=e2e-03'))).toEqual(['e2e-03']);
    expect(slugs(await list(`target_domain=${BETA_HOST}&${sorted}`))).toEqual(
      activeSlugs((link) => link.url.includes(BETA_HOST)),
    );
    await expectInvalid('short_code=bad%20code', 'short_code is malformed');
    const exclusive = 'q has mutually exclusive filter sources';
    await expectInvalid('q=a&short_code=e2e-01', exclusive);
    await expectInvalid(
      `short_code=e2e-01&target_domain=${ALPHA_HOST}`,
      exclusive,
    );
  });

  test('free text is limited to 128 UTF-8 bytes without control bytes', async () => {
    const twoBytes = encodeURIComponent('é');
    expect(await list(`q=${'x'.repeat(128)}`)).toMatchObject({ total: 0 });
    expect(await list(`q=${twoBytes.repeat(64)}`)).toMatchObject({ total: 0 });
    await expectInvalid(`q=${'x'.repeat(129)}`, 'q is malformed');
    // 65 characters, 130 bytes: the limit counts bytes, not characters.
    await expectInvalid(`q=${twoBytes.repeat(65)}`, 'q is malformed');
    await expectInvalid('q=a%01b', 'q is malformed');
    await expectInvalid('q=a%7Fb', 'q is malformed');
    await expectInvalid(`tag=${'x'.repeat(129)}`, 'tag is malformed');
    await expectInvalid(`campaign=${'x'.repeat(129)}`, 'campaign is malformed');
  });

  test('every filter combines with paging and sorting', async () => {
    const body = await list(
      `status=all&tag=even&q=e2e&campaign=${SEED_CAMPAIGN}` +
        '&page=1&page_size=1&sort_by=slug&sort_direction=desc',
    );
    const expected = activeSlugs((link) => link.campaign === SEED_CAMPAIGN);
    expect(body).toMatchObject({ total: expected.length, page_size: 1 });
    expect(slugs(body)).toEqual([expected[expected.length - 1]]);
  });
});

test.describe('url-pairs: strict query parsing', () => {
  test('an unknown parameter is refused, including the global time range', async () => {
    await expectInvalid('evil=1', 'unknown query parameter: evil');
    await expectInvalid('Page=1', 'unknown query parameter: Page');
    await expectInvalid('ev_page=2', 'unknown query parameter: ev_page');
    // Parameters of the analytics endpoints are not declared on this list:
    // the SPA must never forward its global range here.
    await expectInvalid('from=1&to=2', 'unknown query parameter: from');
    await expectInvalid('to=2', 'unknown query parameter: to');
    await expectInvalid('bucket=day', 'unknown query parameter: bucket');
    await expectInvalid('timezone=UTC', 'unknown query parameter: timezone');
    // Shared-vocabulary filters this route does not declare are refused the
    // same way, never silently ignored.
    for (const name of [
      'visitor_profile_id',
      'fingerprint_id',
      'ip_id',
      'referrer_domain',
      'risk_level',
    ]) {
      await expectInvalid(`${name}=x`, `unknown query parameter: ${name}`);
    }
    // target_domain must be a hostname token.
    for (const bad of ['bad%20host', '-edge.example', 'a..b', 'host:8080']) {
      await expectInvalid(`target_domain=${bad}`, 'target_domain is malformed');
    }
  });

  test('a duplicate parameter is refused', async () => {
    await expectInvalid('page=1&page=2', 'duplicate query parameter: page');
    await expectInvalid('q=a&q=a', 'duplicate query parameter: q');
  });

  test('more than 32 parameters and empty segments are refused', async () => {
    const many = Array.from({ length: 33 }, (_, n) => `p${String(n)}=1`);
    await expectInvalid(many.join('&'), 'too many query parameters');
    await expectInvalid('page=1&', 'malformed query string');
  });

  test('exactly what the SPA sends by default is accepted', async () => {
    const body = await list(
      'page=1&page_size=50&sort_by=created_at&sort_direction=desc',
    );
    expect(body).toMatchObject({ total: ACTIVE_COUNT, page: 1, page_size: 50 });
  });
});
