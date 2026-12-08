import type { APIResponse } from '@playwright/test';

import {
  analyticsPublicUrl,
  analyticsUrl,
  API,
  appUrl,
  SKIP_DESCRIPTION,
} from './env';
import { expect, SKIP_SUITE, test } from './fixtures';
import {
  patchUrlPair,
  requestShortLink,
  signInApi,
  VIEW_SLUG,
  type ApiSession,
} from './linkTraffic';
import { DELETED_LINK } from './seed';

/**
 * `GET` and `PATCH /admin/api/v1/url-pairs/{slug}` (-> `link.get` /
 * `link.update`; ADR 0004 §6/§7, threat model T-157 / T-161 / T-162 /
 * T-164) as the REAL admin listener answers them, including what a
 * disable does to the PUBLIC redirect.
 *
 * `src/model/urlPairs.ts`, `src/model/linkEdit.ts`,
 * `src/api/urlPairsApi.ts` and the MSW mock `src/test/msw/urlPairs.ts`
 * assume exactly these statuses, messages and shapes.
 *
 * No browser. All mutations go to links seeded for this file (`lnk-patch`,
 * `lnk-budget`) on the analytics backend; the soft-deleted link lives on
 * the first backend (`e2e-gone`), where every PATCH is refused and so
 * changes nothing. Sessions: one for the reads and
 * the accepted changes, one for the refused bodies, one that spends its
 * whole mutation budget - each stays below 30 mutations per 60 s except
 * the last, which is the point of it.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const PATCH_SLUG = 'lnk-patch';
const BUDGET_SLUG = 'lnk-budget';
const PATCH_TARGET = 'https://alpha.example.com/link-page/patch';
const ISO_SECONDS_Z = /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/;
/** Default `--admin-mutation-rate-limit` (per session, per 60 s). */
const MUTATION_BUDGET = 30;

/** Keys of every `LinkView`, sorted. */
const VIEW_KEYS = [
  'campaign',
  'created_at',
  'expires_at',
  'id',
  'metadata',
  'redirect_type',
  'short_url',
  'slug',
  'stats',
  'status',
  'tags',
  'updated_at',
  'url',
];

interface View {
  id: string;
  slug: string;
  url: string;
  short_url: string;
  created_at: string;
  updated_at: string;
  status: string;
  redirect_type: string;
  tags: string[];
  metadata: Record<string, string>;
  campaign: Record<string, string> | null;
  expires_at: string | null;
  stats: Record<string, unknown>;
}

let session: ApiSession;

test.beforeAll(async ({ playwright }) => {
  if (SKIP_SUITE()) {
    return;
  }
  session = await signInApi(() => playwright.request.newContext());
});

test.afterAll(async () => {
  await session.api.dispose();
});

function path(slug: string): string {
  return `${API}/url-pairs/${slug}`;
}

function get(slug: string, query = ''): Promise<APIResponse> {
  return session.api.get(analyticsUrl(`${path(slug)}${query}`));
}

async function expectError(
  response: APIResponse,
  status: number,
  code: string,
  message?: string,
): Promise<void> {
  expect(response.status(), response.url()).toBe(status);
  const body = (await response.json()) as {
    error: { code: string; message: string; request_id: string };
  };
  expect(Object.keys(body)).toEqual(['error']);
  expect(body.error.code).toBe(code);
  if (message !== undefined) {
    expect(body.error.message).toBe(message);
  }
  expect(body.error.request_id).not.toBe('');
  expect(response.headers()['x-request-id']).toBe(body.error.request_id);
}

/** Asserts a body is a `LinkView` and returns it. */
function expectView(body: unknown, slug: string): View {
  const view = body as View;
  const keys = Object.keys(view).sort();
  // No `enabled`: enabled-ness is the derived `status`. `expires_at` is
  // always there: an RFC 3339 UTC time, or `null` for "never".
  expect(keys).toEqual(VIEW_KEYS);
  if (view.expires_at !== null) {
    expect(view.expires_at).toMatch(ISO_SECONDS_Z);
  }
  expect(view.slug).toBe(slug);
  expect(view.created_at).toMatch(ISO_SECONDS_Z);
  expect(view.updated_at).toMatch(ISO_SECONDS_Z);
  expect(['active', 'disabled', 'expired', 'deleted']).toContain(view.status);
  expect(Array.isArray(view.tags)).toBe(true);
  expect(Object.keys(view.stats).sort()).toEqual([
    'last_accessed_at',
    'redirects_24h',
    'redirects_7d',
    'total_redirects',
  ]);
  return view;
}

async function patched(
  using: ApiSession,
  slug: string,
  body: unknown,
): Promise<View> {
  const response = await patchUrlPair(using, slug, body);
  expect(response.status(), `PATCH ${slug} ${JSON.stringify(body)}`).toBe(200);
  expect(response.headers()['cache-control']).toBe('no-store');
  return expectView(await response.json(), slug);
}

test.describe('url-pair detail: GET', () => {
  test('answers the LinkView, with the short URL on the public origin', async () => {
    const response = await get(VIEW_SLUG);
    expect(response.status()).toBe(200);
    expect(response.headers()['content-type']).toContain('application/json');
    expect(response.headers()['cache-control']).toBe('no-store');
    const view = expectView(await response.json(), VIEW_SLUG);
    expect(view).toMatchObject({
      url: 'https://alpha.example.com/link-page/view',
      // Built by the server from its configured base domain.
      short_url: analyticsPublicUrl(`/${VIEW_SLUG}`),
      status: 'active',
      redirect_type: 'temporary',
      tags: ['linkpage', 'detail'],
      metadata: {},
      campaign: { name: 'spring', source: 'e2e' },
    });
  });

  test('errors: 401, 404, 400 for a bad slug or any parameter, 405 + Allow', async ({
    request,
  }) => {
    await expectError(
      await request.get(analyticsUrl(path(VIEW_SLUG))),
      401,
      'not_authenticated',
    );
    await expectError(
      await get('lnk-nobody'),
      404,
      'not_found',
      'Link not found',
    );
    for (const slug of ['ab', 'a%2Fb', 'a%5Cb', '-abc', 'x'.repeat(65)]) {
      await expectError(
        await get(slug),
        400,
        'invalid_request',
        'invalid slug',
      );
    }
    await expectError(
      await get(VIEW_SLUG, '?expand=stats'),
      400,
      'invalid_request',
      'unknown query parameter: expand',
    );
    for (const method of ['POST', 'PUT', 'DELETE']) {
      const response = await session.api.fetch(analyticsUrl(path(VIEW_SLUG)), {
        method,
        headers: {
          'Content-Type': 'application/json',
          'X-CSRF-Token': session.csrf,
        },
        data: '{}',
      });
      expect(response.status(), method).toBe(405);
      expect(response.headers().allow).toBe('GET, PATCH');
    }
  });
});

test.describe('url-pair detail: PATCH accepted', () => {
  test('{} changes nothing and answers the current view', async () => {
    const before = expectView(await (await get(PATCH_SLUG)).json(), PATCH_SLUG);
    const after = await patched(session, PATCH_SLUG, {});
    // Everything but `updated_at` - the redirect statistics included.
    expect({ ...after, updated_at: '' }).toEqual({ ...before, updated_at: '' });
    expect(after.expires_at).toBeNull();
  });

  test('disable stops the public redirect (410); enable restores it', async () => {
    const live = await requestShortLink({ path: `/${PATCH_SLUG}` });
    expect([live.status, live.location]).toEqual([302, PATCH_TARGET]);

    const disabled = await patched(session, PATCH_SLUG, { enabled: false });
    expect(disabled.status).toBe('disabled');
    // T-161: checked on the PUBLIC listener, both forms, right away.
    for (const form of [`/${PATCH_SLUG}`, `/r/${PATCH_SLUG}`]) {
      const refused = await requestShortLink({ path: form });
      expect([form, refused.status, refused.location]).toEqual([
        form,
        410,
        null,
      ]);
    }
    // Disabling again is not an error.
    expect(
      (await patched(session, PATCH_SLUG, { enabled: false })).status,
    ).toBe('disabled');

    const enabled = await patched(session, PATCH_SLUG, { enabled: true });
    expect(enabled.status).toBe('active');
    const restored = await requestShortLink({ path: `/${PATCH_SLUG}` });
    expect([restored.status, restored.location]).toEqual([302, PATCH_TARGET]);
  });

  test('tags, metadata and campaign are replaced when present, cleared when empty', async () => {
    const set = await patched(session, PATCH_SLUG, {
      tags: ['one', 'two'],
      metadata: { owner: 'e2e', note: 'a=b' },
      campaign: { name: 'autumn', medium: 'email' },
    });
    expect(set.tags).toEqual(['one', 'two']);
    expect(set.metadata).toEqual({ owner: 'e2e', note: 'a=b' });
    expect(set.campaign).toEqual({ name: 'autumn', medium: 'email' });

    // A field that is not sent is left alone.
    const partial = await patched(session, PATCH_SLUG, { tags: ['three'] });
    expect(partial.tags).toEqual(['three']);
    expect(partial.metadata).toEqual({ owner: 'e2e', note: 'a=b' });
    expect(partial.campaign).toEqual({ name: 'autumn', medium: 'email' });

    const cleared = await patched(session, PATCH_SLUG, {
      tags: [],
      metadata: {},
      campaign: null,
    });
    expect(cleared.tags).toEqual([]);
    expect(cleared.metadata).toEqual({});
    expect(cleared.campaign).toBeNull();
    // What a later read sees is what the PATCH answered.
    const read = expectView(await (await get(PATCH_SLUG)).json(), PATCH_SLUG);
    expect([read.tags, read.metadata, read.campaign]).toEqual([[], {}, null]);
  });

  test('expires_at takes an RFC 3339 UTC time or null, and drives the status', async () => {
    const future = await patched(session, PATCH_SLUG, {
      expires_at: '2090-01-01T00:00:00Z',
    });
    expect([future.status, future.expires_at]).toEqual([
      'active',
      '2090-01-01T00:00:00Z',
    ]);
    // The view of a later read - and of the list - carries the same value.
    const read = expectView(await (await get(PATCH_SLUG)).json(), PATCH_SLUG);
    expect(read.expires_at).toBe('2090-01-01T00:00:00Z');
    const listed = (await (
      await session.api.get(
        analyticsUrl(`${API}/url-pairs?short_code=${PATCH_SLUG}`),
      )
    ).json()) as { items: View[] };
    expect(listed.items.map((item) => [item.slug, item.expires_at])).toEqual([
      [PATCH_SLUG, '2090-01-01T00:00:00Z'],
    ]);
    // A PATCH of another field leaves the expiry alone.
    const tagged = await patched(session, PATCH_SLUG, { tags: ['kept'] });
    expect(tagged.expires_at).toBe('2090-01-01T00:00:00Z');
    await patched(session, PATCH_SLUG, { tags: [] });

    // A moment in the past is accepted and expires the link at once.
    const past = await patched(session, PATCH_SLUG, {
      expires_at: '2020-01-01T00:00:00Z',
    });
    expect([past.status, past.expires_at]).toEqual([
      'expired',
      '2020-01-01T00:00:00Z',
    ]);
    const cleared = await patched(session, PATCH_SLUG, { expires_at: null });
    expect([cleared.status, cleared.expires_at]).toEqual(['active', null]);
    // Anything that is not an RFC 3339 UTC time is refused in these words.
    for (const bad of ['tomorrow', '2090-01-01', '2090-01-01T00:00:00+01:00', 5]) {
      await expectError(
        await patchUrlPair(session, PATCH_SLUG, { expires_at: bad }),
        400,
        'invalid_request',
        'expires_at: invalid_timestamp',
      );
    }
    expect(
      expectView(await (await get(PATCH_SLUG)).json(), PATCH_SLUG).expires_at,
    ).toBeNull();
    const restored = await requestShortLink({ path: `/${PATCH_SLUG}` });
    expect(restored.status).toBe(302);
  });
});

test.describe('url-pair detail: PATCH refused', () => {
  let other: ApiSession;

  test.beforeAll(async ({ playwright }) => {
    if (SKIP_SUITE()) {
      return;
    }
    other = await signInApi(() => playwright.request.newContext());
  });

  test.afterAll(async () => {
    await other.api.dispose();
  });

  /** Sends a raw PATCH with the given headers and body text. */
  function raw(
    slug: string,
    data: string,
    headers: Record<string, string>,
    query = '',
  ): Promise<APIResponse> {
    return other.api.patch(analyticsUrl(`${path(slug)}${query}`), {
      headers,
      data,
    });
  }

  function good(): Record<string, string> {
    return { 'Content-Type': 'application/json', 'X-CSRF-Token': other.csrf };
  }

  async function unchanged(): Promise<void> {
    const view = expectView(await (await get(PATCH_SLUG)).json(), PATCH_SLUG);
    expect([view.status, view.url, view.redirect_type, view.slug]).toEqual([
      'active',
      PATCH_TARGET,
      'temporary',
      PATCH_SLUG,
    ]);
  }

  test('immutable and unknown fields are 400 invalid_request', async () => {
    const cases: [unknown, string][] = [
      [{ target_url: 'https://evil.example/' }, 'target_url: unknown'],
      [{ url: 'https://evil.example/' }, 'url: unknown'],
      [{ redirect_type: 'permanent' }, 'redirect_type: unknown'],
      [{ enabled: false, bogus: 1 }, 'bogus: unknown'],
      // A body slug can never override the path, not even the same one.
      [
        { slug: VIEW_SLUG, enabled: false },
        'body cannot override the path parameter',
      ],
      [
        { slug: PATCH_SLUG, enabled: false },
        'body cannot override the path parameter',
      ],
      [{ enabled: 'no' }, 'enabled: wrong_type'],
      [{ tags: 'one' }, 'tags: wrong_type'],
      [{ tags: ['has space'] }, 'tags violate constraints'],
    ];
    for (const [body, message] of cases) {
      await expectError(
        await patchUrlPair(other, PATCH_SLUG, body),
        400,
        'invalid_request',
        message,
      );
    }
    await unchanged();
    // The other link was not touched through the body slug either.
    const view = expectView(await (await get(VIEW_SLUG)).json(), VIEW_SLUG);
    expect(view.status).toBe('active');
  });

  test('the body must be a JSON object of at most 16 KiB, with no query string', async () => {
    for (const data of ['[1]', '"enabled"', '{bad', '']) {
      await expectError(
        await raw(PATCH_SLUG, data, good()),
        400,
        'invalid_request',
        'request body must be a JSON object',
      );
    }
    await expectError(
      await raw(
        PATCH_SLUG,
        JSON.stringify({ metadata: { note: 'x'.repeat(17 * 1024) } }),
        good(),
      ),
      400,
      'invalid_request',
      'request body too large',
    );
    await expectError(
      await raw(PATCH_SLUG, '{"enabled":false}', good(), '?force=1'),
      400,
      'invalid_request',
      'query parameters are not accepted on this route',
    );
    await unchanged();
  });

  test('slug and session checks: 400, 404, 401, 415, 403 csrf_failed - no side effect', async ({
    request,
  }) => {
    await expectError(
      await raw('a%2Fb', '{"enabled":false}', good()),
      400,
      'invalid_request',
      'invalid slug',
    );
    await expectError(
      await raw('lnk-nobody', '{"enabled":false}', good()),
      404,
      'not_found',
      'Link not found',
    );
    await expectError(
      await request.patch(analyticsUrl(path(PATCH_SLUG)), {
        headers: { 'Content-Type': 'application/json' },
        data: '{"enabled":false}',
      }),
      401,
      'not_authenticated',
    );
    await expectError(
      await raw(PATCH_SLUG, '{"enabled":false}', {
        'Content-Type': 'text/plain',
        'X-CSRF-Token': other.csrf,
      }),
      415,
      'unsupported_media_type',
    );
    await expectError(
      await raw(PATCH_SLUG, '{"enabled":false}', {
        'Content-Type': 'application/json',
      }),
      403,
      'csrf_failed',
      'csrf validation failed',
    );
    await expectError(
      await raw(PATCH_SLUG, '{"enabled":false}', {
        'Content-Type': 'application/json',
        'X-CSRF-Token': 'f'.repeat(64),
      }),
      403,
      'csrf_failed',
    );
    // A token of another session is not this session's token.
    await expectError(
      await raw(PATCH_SLUG, '{"enabled":false}', {
        'Content-Type': 'application/json',
        'X-CSRF-Token': session.csrf,
      }),
      403,
      'csrf_failed',
    );
    await unchanged();
    const live = await requestShortLink({ path: `/${PATCH_SLUG}` });
    expect(live.status).toBe(302);
  });
});

test.describe('url-pair detail: mutation budget', () => {
  test('429 rate_limited + Retry-After per session; reads have their own budget', async ({
    playwright,
  }) => {
    test.setTimeout(60_000);
    const spender = await signInApi(() => playwright.request.newContext());
    try {
      let limited: APIResponse | undefined;
      let accepted = 0;
      for (let attempt = 0; attempt < MUTATION_BUDGET + 5; attempt += 1) {
        const response = await patchUrlPair(spender, BUDGET_SLUG, {});
        if (response.status() === 429) {
          limited = response;
          break;
        }
        expect(response.status()).toBe(200);
        accepted += 1;
      }
      expect(accepted).toBe(MUTATION_BUDGET);
      if (limited === undefined) {
        throw new Error('the mutation budget was never spent');
      }
      await expectError(limited, 429, 'rate_limited', 'too many requests');
      const retryAfter = Number(limited.headers()['retry-after']);
      expect(Number.isInteger(retryAfter)).toBe(true);
      expect(retryAfter).toBeGreaterThanOrEqual(1);
      expect(retryAfter).toBeLessThanOrEqual(60);

      // The refused change did not happen ...
      const refused = await patchUrlPair(spender, BUDGET_SLUG, {
        enabled: false,
      });
      expect(refused.status()).toBe(429);
      // ... the same session still reads (a separate, larger budget) ...
      const read = await spender.api.get(analyticsUrl(path(BUDGET_SLUG)));
      expect(read.status()).toBe(200);
      expect(expectView(await read.json(), BUDGET_SLUG).status).toBe('active');
      const list = await spender.api.get(
        analyticsUrl(`${API}/analytics/links/${BUDGET_SLUG}/events`),
      );
      expect(list.status()).toBe(200);
      // ... and another session still mutates: the budget is per session.
      const fromOther = await patchUrlPair(session, BUDGET_SLUG, {});
      expect(fromOther.status()).toBe(200);
    } finally {
      await spender.api.dispose();
    }
  });
});

test.describe('url-pair detail: a soft-deleted link', () => {
  const GONE = DELETED_LINK.slug;
  let main: ApiSession;

  test.beforeAll(async ({ playwright }) => {
    if (SKIP_SUITE()) {
      return;
    }
    main = await signInApi(() => playwright.request.newContext(), appUrl);
  });

  test.afterAll(async () => {
    await main.api.dispose();
  });

  async function read(): Promise<View> {
    const response = await main.api.get(appUrl(path(GONE)));
    expect(response.status()).toBe(200);
    return expectView(await response.json(), GONE);
  }

  test('GET still answers it, with status "deleted"', async () => {
    const view = await read();
    expect([view.status, view.url, view.expires_at]).toEqual([
      'deleted',
      DELETED_LINK.url,
      null,
    ]);
  });

  test('every PATCH is 409 slug_conflict and changes nothing', async () => {
    const before = await read();
    for (const body of [
      { tags: ['revived'] },
      { enabled: true },
      { enabled: false },
      { expires_at: '2090-01-01T00:00:00Z' },
      {},
    ]) {
      await expectError(
        await patchUrlPair(main, GONE, body, appUrl),
        409,
        'slug_conflict',
        'slug belongs to a deleted link; restore it first',
      );
    }
    // The body is still validated first: a malformed one is a 400.
    await expectError(
      await patchUrlPair(main, GONE, { bogus: 1 }, appUrl),
      400,
      'invalid_request',
      'bogus: unknown',
    );
    expect(await read()).toEqual(before);
  });

  test('its analytics routes answer like those of any other link', async () => {
    const base = `${API}/analytics/links/${GONE}`;
    const summary = await main.api.get(appUrl(base));
    expect(summary.status()).toBe(200);
    expect(await summary.json()).toMatchObject({
      slug: GONE,
      status: 'deleted',
      redirects: 0,
      last_redirect: null,
    });
    for (const part of ['timeseries', 'referrers', 'visitors', 'events']) {
      const response = await main.api.get(appUrl(`${base}/${part}`));
      expect(response.status(), part).toBe(200);
    }
    // It is listed only on request.
    const slugsOf = async (query: string): Promise<string[]> => {
      const response = await main.api.get(
        appUrl(`${API}/analytics/links?${query}`),
      );
      expect(response.status(), query).toBe(200);
      const body = (await response.json()) as { items: { slug: string }[] };
      return body.items.map((item) => item.slug);
    };
    expect(await slugsOf('status=deleted')).toEqual([GONE]);
    expect(await slugsOf('page_size=100')).not.toContain(GONE);
    expect(await slugsOf('status=all&page_size=100')).toContain(GONE);
  });
});
