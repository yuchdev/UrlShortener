import { describe, expect, it } from 'vitest';

import type { LinkUpdatePatch } from '../model/linkEdit';
import {
  ADMIN_IDENTITY,
  MOCK_MUTATION_RETRY_AFTER_SECONDS,
  MOCK_RETRY_AFTER_SECONDS,
  mockBackend,
  READ_ONLY_IDENTITY,
} from '../test/msw/mockBackend';
import { makeUrlPair, mockUrlPairs } from '../test/msw/urlPairs';
import { ApiError } from './apiClient';
import { fetchMe } from './authApi';
import {
  fetchUrlPair,
  setUrlPairEnabled,
  updateUrlPair,
  urlPairDetailKey,
} from './urlPairsApi';

const PATH = '/admin/api/v1/url-pairs/promo';

/** Signs in and loads the CSRF token the way the app does. */
async function signIn(identity = ADMIN_IDENTITY): Promise<void> {
  mockUrlPairs.seed([makeUrlPair(1, { slug: 'promo' })]);
  mockBackend.signIn(identity);
  await fetchMe();
}

async function failure(promise: Promise<unknown>): Promise<ApiError> {
  try {
    await promise;
  } catch (error) {
    if (error instanceof ApiError) {
      return error;
    }
    throw error;
  }
  throw new Error('expected the call to fail');
}

describe('urlPairsApi', () => {
  it('reads one link and keys it by slug', async () => {
    await signIn();
    await expect(fetchUrlPair('promo')).resolves.toMatchObject({
      slug: 'promo',
      status: 'active',
    });
    expect(urlPairDetailKey('promo')).toEqual(['url-pairs', 'detail', 'promo', {}]);
    expect((await failure(fetchUrlPair('missing'))).code).toBe('not_found');
    // A hostile slug stays one encoded segment and is refused by the server.
    const refused = await failure(fetchUrlPair('a/b'));
    expect(refused.status).toBe(400);
    expect(
      mockBackend.requests.map((entry) => entry.path),
    ).toContain('/admin/api/v1/url-pairs/a%2Fb');
  });

  it('sets enabled with exactly {"enabled": bool}, CSRF and JSON', async () => {
    await signIn();
    await expect(setUrlPairEnabled('promo', false)).resolves.toMatchObject({
      status: 'disabled',
    });
    await expect(setUrlPairEnabled('promo', true)).resolves.toMatchObject({
      status: 'active',
    });
    expect(mockUrlPairs.patches.map((patch) => patch.body)).toEqual([
      { enabled: false },
      { enabled: true },
    ]);
    const [first] = mockBackend.requestsTo('PATCH', PATH);
    expect(first?.headers.get('X-CSRF-Token')).toBe(mockBackend.csrf);
    expect(first?.headers.get('Content-Type')).toBe('application/json');
  });

  it('updates only what it is given', async () => {
    await signIn();
    await updateUrlPair('promo', { tags: ['a'], campaign: null });
    expect(mockUrlPairs.patches[0]?.body).toEqual({ tags: ['a'], campaign: null });
    expect(mockUrlPairs.all[0]).toMatchObject({ tags: ['a'], campaign: null });
  });

  it.each(['target_url', 'url', 'slug', 'redirect_type', 'anything'])(
    'has %s refused by the server as an unknown field, changing nothing',
    async (field) => {
      await signIn();
      const before = mockUrlPairs.all[0];
      const error = await failure(
        updateUrlPair('promo', { [field]: 'x' } as LinkUpdatePatch),
      );
      expect(error.status).toBe(400);
      expect(error.code).toBe('invalid_request');
      expect(error.requestId).toMatch(/^req_test_/);
      expect(mockUrlPairs.all[0]).toEqual(before);
    },
  );

  it('surfaces 403 for a read-only session, 404 and 429 with Retry-After', async () => {
    await signIn(READ_ONLY_IDENTITY);
    const denied = await failure(setUrlPairEnabled('promo', false));
    expect([denied.status, denied.code]).toEqual([403, 'not_authorized']);
    expect(mockUrlPairs.all[0]?.status).toBe('active');

    await signIn();
    expect((await failure(setUrlPairEnabled('missing', false))).status).toBe(404);
    mockBackend.rateLimitMutations(1);
    const limited = await failure(setUrlPairEnabled('promo', false));
    expect([limited.status, limited.code, limited.retryAfterSeconds]).toEqual([
      429,
      'rate_limited',
      MOCK_MUTATION_RETRY_AFTER_SECONDS,
    ]);
    expect(mockUrlPairs.all[0]?.status).toBe('active');
  });

  it('surfaces 409 slug_conflict for a soft-deleted link, whatever the change', async () => {
    await signIn();
    mockUrlPairs.replace('promo', { status: 'deleted' });
    const changes: (() => Promise<unknown>)[] = [
      () => setUrlPairEnabled('promo', false),
      () => setUrlPairEnabled('promo', true),
      () => updateUrlPair('promo', { tags: ['x'] }),
      () => updateUrlPair('promo', {}),
    ];
    for (const change of changes) {
      const refused = await failure(change());
      expect([refused.status, refused.code, refused.message]).toEqual([
        409,
        'slug_conflict',
        'slug belongs to a deleted link; restore it first',
      ]);
      expect(refused.requestId).toMatch(/^req_test_\d+$/);
    }
    expect(mockUrlPairs.all[0]).toMatchObject({ status: 'deleted', tags: ['odd'] });
    // It can still be read (as `link.get` serves deleted links).
    await expect(fetchUrlPair('promo')).resolves.toMatchObject({
      status: 'deleted',
    });
    // A read-only session is refused for its role before the link is looked at.
    await signIn(READ_ONLY_IDENTITY);
    mockUrlPairs.replace('promo', { status: 'deleted' });
    const denied = await failure(setUrlPairEnabled('promo', false));
    expect([denied.status, denied.code, denied.message]).toEqual([
      403,
      'not_authorized',
      'permission denied',
    ]);
  });

  it('always carries expires_at and applies it as sent', async () => {
    await signIn();
    expect((await fetchUrlPair('promo')).expires_at).toBeNull();
    const set = await updateUrlPair('promo', {
      expires_at: '2090-01-01T00:00:00Z',
    });
    expect([set?.expires_at, set?.status]).toEqual([
      '2090-01-01T00:00:00Z',
      'active',
    ]);
    expect((await fetchUrlPair('promo')).expires_at).toBe('2090-01-01T00:00:00Z');
    // The server accepts a past moment: the link is expired at once.
    const past = await updateUrlPair('promo', {
      expires_at: '2020-01-01T00:00:00Z',
    });
    expect([past?.expires_at, past?.status]).toEqual([
      '2020-01-01T00:00:00Z',
      'expired',
    ]);
    const cleared = await updateUrlPair('promo', { expires_at: null });
    expect([cleared?.expires_at, cleared?.status]).toEqual([null, 'active']);
    const invalid = await failure(
      updateUrlPair('promo', { expires_at: 'tomorrow' }),
    );
    expect([invalid.status, invalid.message]).toEqual([
      400,
      'expires_at: invalid_timestamp',
    ]);
    // A PATCH never touches the redirect statistics.
    expect((await fetchUrlPair('promo')).stats).toEqual(makeUrlPair(1).stats);
  });

  it('keeps the mutation budget and the read budget apart', async () => {
    await signIn();
    // Mutations refused: reads are still served.
    mockBackend.rateLimitMutations();
    const refused = await failure(setUrlPairEnabled('promo', false));
    expect(refused.retryAfterSeconds).toBe(MOCK_MUTATION_RETRY_AFTER_SECONDS);
    await expect(fetchUrlPair('promo')).resolves.toMatchObject({
      slug: 'promo',
      status: 'active',
    });

    // Reads refused: a mutation still goes through, and its `Retry-After`
    // is the read budget's when a read is refused afterwards.
    mockBackend.rateLimitMutations(0);
    mockBackend.rateLimitReads();
    await expect(setUrlPairEnabled('promo', false)).resolves.toMatchObject({
      status: 'disabled',
    });
    const read = await failure(fetchUrlPair('promo'));
    expect([read.status, read.retryAfterSeconds]).toEqual([
      429,
      MOCK_RETRY_AFTER_SECONDS,
    ]);
  });
});
