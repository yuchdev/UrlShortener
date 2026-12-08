import { act, waitFor } from '@testing-library/react';
import { http, HttpResponse } from 'msw';
import { describe, expect, it } from 'vitest';

import { ApiError } from '../api/apiClient';
import {
  describeApiError,
  fetchPage,
  fetchResource,
  isRetryableApiError,
  toApiError,
  toQueryParams,
} from '../api/queryApi';
import { buildQueryKey } from '../api/queryKeys';
import { useAuth } from '../auth/useAuth';
import { presetDateRange, SECONDS_PER_DAY } from '../model/analytics';
import { LINK_SORT_FIELDS, type PageResponse } from '../model/pagination';
import { apiPath } from '../test/msw/handlers';
import {
  ADMIN_IDENTITY,
  apiErrorResponse,
  mockBackend,
  rejectIfRateLimited,
  rejectUnlessAuthorized,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderHookInRouter } from '../test/renderHookInRouter';
import { useDateRange } from './useDateRange';
import { useFilters } from './useFilters';
import { retryRead, usePagedQuery } from './usePagedQuery';
import { usePagination } from './usePagination';
import { useTimeRangeQuery } from './useTimeRangeQuery';

interface Thing {
  id: number;
}

const THINGS = '/admin/api/v1/things';
const TOTAL = 120;

const PAGINATION = {
  sortFields: LINK_SORT_FIELDS,
  defaultSortBy: 'created_at',
} as const;

/** Serves `page_response` for /things exactly as the wire contract says. */
function serveThings(options: { gate?: Promise<void> } = {}) {
  server.use(
    http.get(apiPath('/things'), async ({ request }) => {
      mockBackend.record(request);
      const rejection = rejectUnlessAuthorized(request);
      if (rejection !== null) {
        return rejection;
      }
      const limited = rejectIfRateLimited();
      if (limited !== null) {
        return limited;
      }
      const url = new URL(request.url);
      const page = Number(url.searchParams.get('page'));
      const pageSize = Number(url.searchParams.get('page_size'));
      if (page > 1 && options.gate !== undefined) {
        await options.gate;
      }
      const first = (page - 1) * pageSize;
      const count = Math.max(0, Math.min(pageSize, TOTAL - first));
      const body: PageResponse<Thing> = {
        items: Array.from({ length: count }, (_, index) => ({
          id: first + index + 1,
        })),
        total: TOTAL,
        page,
        page_size: pageSize,
      };
      return HttpResponse.json(body);
    }),
  );
}

function useThings() {
  const pagination = usePagination(PAGINATION);
  const filters = useFilters(['status', 'q']);
  const query = usePagedQuery<Thing>({
    scope: ['things', 'list'],
    path: '/things',
    page: pagination.pageRequest,
    filters: filters.filters,
  });
  // Spread during render, as a component reads the fields it shows: React
  // Query re-renders only for result fields that were read.
  return { pagination, filters, query: { ...query }, auth: useAuth() };
}

function lastQuery(): URLSearchParams {
  const seen = mockBackend.requestsTo('GET', THINGS);
  const last = seen[seen.length - 1];
  return new URLSearchParams(last?.path.split('?')[1] ?? '');
}

async function caught(promise: Promise<unknown>): Promise<ApiError> {
  try {
    await promise;
  } catch (error) {
    expect(error).toBeInstanceOf(ApiError);
    return error as ApiError;
  }
  throw new Error('expected the request to fail');
}

describe('wire encoding', () => {
  it('encodes pagination, filters and the time range as flat parameters', () => {
    expect(
      toQueryParams({
        page: { page: 2, page_size: 25, sort_by: 'slug', sort_direction: 'asc' },
        filters: { status: 'active', q: 'promo' },
        range: { from: 100, to: 200, bucket: 'day', timezone: 'UTC' },
        params: { slug: 'abc' },
      }),
    ).toEqual({
      page: 2,
      page_size: 25,
      sort_by: 'slug',
      sort_direction: 'asc',
      status: 'active',
      q: 'promo',
      from: 100,
      to: 200,
      bucket: 'day',
      timezone: 'UTC',
      slug: 'abc',
    });
  });

  it('lets shared names win over endpoint-specific parameters', () => {
    expect(
      toQueryParams({
        page: { page: 1, page_size: 50 },
        params: { page: 999, page_size: 100000 },
      }),
    ).toEqual({ page: 1, page_size: 50 });
  });
});

describe('query keys', () => {
  it('are hierarchical and hold everything that affects the response', () => {
    const page = { page: 2, page_size: 50 };
    const filters = { status: 'active' } as const;
    const range = presetDateRange('7d', 'utc');
    expect(
      buildQueryKey(['url-pairs', 'list'], { page, filters, range }),
    ).toEqual(['url-pairs', 'list', { page, filters, range }]);
    expect(buildQueryKey(['settings'])).toEqual(['settings', {}]);
  });

  it('refuse the auth scope, which survives logout', () => {
    expect(() => buildQueryKey(['auth', 'things'])).toThrow(/reserved/);
  });
});

describe('error surface', () => {
  it('passes an ApiError through and wraps anything else', () => {
    const original = new ApiError(404, 'not_found', 'nope', 'req_9');
    expect(toApiError(original)).toBe(original);

    const wrapped = toApiError(new TypeError('secret detail'));
    expect(wrapped).toBeInstanceOf(ApiError);
    expect(wrapped.code).toBe('client_error');
    expect(wrapped.status).toBe(0);
    expect(wrapped.message).not.toContain('secret detail');
  });

  it('retries only transport failures and 5xx, once', () => {
    const network = new ApiError(0, 'network_error', 'x');
    const server500 = new ApiError(500, 'internal_error', 'x');
    const invalid = new ApiError(400, 'invalid_request', 'x');
    const limited = new ApiError(429, 'rate_limited', 'x');
    const missing = new ApiError(404, 'not_found', 'x');
    expect(isRetryableApiError(network)).toBe(true);
    expect(isRetryableApiError(server500)).toBe(true);
    expect(isRetryableApiError(invalid)).toBe(false);
    expect(isRetryableApiError(limited)).toBe(false);
    expect(isRetryableApiError(missing)).toBe(false);
    expect(retryRead(0, network)).toBe(true);
    expect(retryRead(1, network)).toBe(false);
    expect(retryRead(0, invalid)).toBe(false);
  });

  it.each([
    ['invalid_request', 400, 'Invalid request', false],
    ['not_found', 404, 'Not found', false],
    ['rate_limited', 429, 'Too many requests', true],
    ['network_error', 0, 'Server unreachable', true],
    ['not_authenticated', 401, 'Signed out', false],
    ['not_authorized', 403, 'Not allowed', false],
    ['invalid_response', 200, 'Unexpected response', false],
    ['internal_error', 500, 'Something went wrong', true],
    ['some_future_code', 418, 'Something went wrong', false],
  ])('describes %s', (code, status, title, retryable) => {
    const description = describeApiError(
      new ApiError(status, code, 'Invalid page_size', 'req_42'),
    );
    expect(description.title).toBe(title);
    expect(description.retryable).toBe(retryable);
    expect(description.requestId).toBe('req_42');
    expect(description.message).not.toBe('');
  });

  it('shows the server message for invalid_request only', () => {
    expect(
      describeApiError(new ApiError(400, 'invalid_request', 'Invalid page_size'))
        .message,
    ).toBe('Invalid page_size');
    expect(
      describeApiError(new ApiError(500, 'repository', 'pq: connection refused'))
        .message,
    ).not.toContain('pq:');
  });
});

describe('describeApiError: rate limiting', () => {
  it('names the wait when the server sent Retry-After', () => {
    expect(
      describeApiError(new ApiError(429, 'rate_limited', 'x', 'req_1', 29)),
    ).toEqual({
      title: 'Too many requests',
      message: 'This session sent too many requests. Try again in 29 s.',
      retryable: true,
      requestId: 'req_1',
    });
  });

  it.each([undefined, 0])('stays vague for Retry-After %s', (seconds) => {
    expect(
      describeApiError(new ApiError(429, 'rate_limited', 'x', 'r', seconds))
        .message,
    ).toBe(
      'This session sent too many requests. Wait a moment, then try again.',
    );
  });
});

describe('fetchResource: the all-builds structural guard', () => {
  const isThing = (body: unknown): body is Thing =>
    typeof body === 'object' &&
    body !== null &&
    typeof (body as { id?: unknown }).id === 'number';

  it('returns a body the guard accepts and refuses any other as invalid_response', async () => {
    let body: unknown = { id: 7 };
    server.use(
      http.get(
        apiPath('/thing'),
        () =>
          new Response(JSON.stringify(body), {
            headers: { 'Content-Type': 'application/json' },
          }),
      ),
    );
    mockBackend.signIn(ADMIN_IDENTITY);
    // No schema is given: only the guard stands between the body and the
    // caller, as in a release build.
    await expect(
      fetchResource<Thing>('/thing', {}, { guard: isThing }),
    ).resolves.toEqual({ id: 7 });

    for (const malformed of [{ id: '7' }, {}, [], 'text', 0, false]) {
      body = malformed;
      const error = await caught(
        fetchResource<Thing>('/thing', {}, { guard: isThing }),
      );
      expect(error.code, JSON.stringify(malformed)).toBe('invalid_response');
      expect(error.status).toBe(200);
      expect(describeApiError(error)).toMatchObject({
        title: 'Unexpected response',
        retryable: false,
      });
    }
  });
});

describe('fetchPage / fetchResource', () => {
  it('returns a valid page', async () => {
    serveThings();
    mockBackend.signIn(ADMIN_IDENTITY);
    const page = await fetchPage<Thing>('/things', { page: 2, page_size: 50 });
    expect(page.total).toBe(TOTAL);
    expect(page.items[0]).toEqual({ id: 51 });
  });

  it.each([
    ['invalid_request', 400],
    ['not_found', 404],
    ['rate_limited', 429],
  ])('maps a %s answer to an ApiError', async (code, status) => {
    server.use(
      http.get(apiPath('/things'), () =>
        apiErrorResponse(status, code, `mock ${code}`),
      ),
    );
    const error = await caught(fetchPage<Thing>('/things', {}));
    expect(error.status).toBe(status);
    expect(error.code).toBe(code);
    expect(error.message).toBe(`mock ${code}`);
    expect(error.requestId).toMatch(/^req_test_/);
  });

  it('maps a transport failure to network_error', async () => {
    server.use(http.get(apiPath('/things'), () => HttpResponse.error()));
    const error = await caught(fetchPage<Thing>('/things', {}));
    expect(error.status).toBe(0);
    expect(error.code).toBe('network_error');
  });

  it.each([
    ['the raw command shape', { items: [], total: 0, offset: 0, limit: 50 }],
    ['a nested pagination object', { items: [], pagination: { total: 0 } }],
    ['an extra envelope field', { items: [], total: 0, page: 1, page_size: 50, extra: 1 }],
    ['a bare array', [1, 2, 3]],
    ['null', null],
  ])('rejects %s as invalid_response', async (_name, body) => {
    server.use(http.get(apiPath('/things'), () => HttpResponse.json(body)));
    const error = await caught(fetchPage<Thing>('/things', {}));
    expect(error.code).toBe('invalid_response');
  });

  it('validates items against a supplied schema in dev/test', async () => {
    serveThings();
    mockBackend.signIn(ADMIN_IDENTITY);
    const good = () =>
      import('../api/schemas').then(({ z }) => z.object({ id: z.number() }));
    const bad = () =>
      import('../api/schemas').then(({ z }) => z.object({ id: z.string() }));

    await expect(
      fetchPage<Thing>('/things', { page: 1, page_size: 2 }, { schema: good }),
    ).resolves.toMatchObject({ total: TOTAL });
    const error = await caught(
      fetchPage<{ id: string }>(
        '/things',
        { page: 1, page_size: 2 },
        { schema: bad },
      ),
    );
    expect(error.code).toBe('invalid_response');
    expect(error.message).toContain('items.0.id');
  });

  it('rethrows an abort untouched', async () => {
    serveThings();
    mockBackend.signIn(ADMIN_IDENTITY);
    const controller = new AbortController();
    controller.abort();
    await expect(
      fetchPage<Thing>('/things', {}, { signal: controller.signal }),
    ).rejects.toMatchObject({ name: 'AbortError' });
  });

  it('fetchResource returns a body, validates it, and maps errors', async () => {
    server.use(
      http.get(apiPath('/thing'), () => HttpResponse.json({ id: 7 })),
      http.get(apiPath('/empty'), () => new HttpResponse(null, { status: 204 })),
      http.get(apiPath('/missing'), () =>
        apiErrorResponse(404, 'not_found', 'gone'),
      ),
    );
    await expect(fetchResource<Thing>('/thing')).resolves.toEqual({ id: 7 });
    const mismatch = await caught(
      fetchResource<{ id: string }>(
        '/thing',
        {},
        {
          schema: () =>
            import('../api/schemas').then(({ z }) =>
              z.object({ id: z.string() }),
            ),
        },
      ),
    );
    expect(mismatch.code).toBe('invalid_response');
    expect((await caught(fetchResource('/empty'))).code).toBe(
      'invalid_response',
    );
    expect((await caught(fetchResource('/missing'))).code).toBe('not_found');
  });
});

describe('usePagedQuery', () => {
  it('requests the first page with the wire parameter names', async () => {
    serveThings();
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });

    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });
    expect(hook.result.current.query.data?.items).toHaveLength(50);
    expect(hook.result.current.query.data?.total).toBe(TOTAL);
    expect(Object.fromEntries(lastQuery())).toEqual({
      page: '1',
      page_size: '50',
      sort_by: 'created_at',
      sort_direction: 'desc',
    });
  });

  it('sends clamped values for a hostile URL', async () => {
    serveThings();
    const hook = await renderHookInRouter(useThings, {
      as: ADMIN_IDENTITY,
      path: '/list?page=2&page_size=99999&sort_by=password&status=bogus&q=ok',
    });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });
    expect(Object.fromEntries(lastQuery())).toEqual({
      page: '2',
      page_size: '500',
      sort_by: 'created_at',
      sort_direction: 'desc',
      q: 'ok',
    });
  });

  it('keeps the previous page visible while the next one loads', async () => {
    let release: () => void = () => undefined;
    const gate = new Promise<void>((resolve) => {
      release = resolve;
    });
    serveThings({ gate });
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });
    const firstPage = hook.result.current.query.data;

    await act(async () => {
      hook.result.current.pagination.setPage(2);
      await Promise.resolve();
    });
    await waitFor(() => {
      expect(hook.result.current.pagination.pageRequest.page).toBe(2);
      expect(hook.result.current.query.isFetching).toBe(true);
    });
    // Page 2 is still in flight: page 1 stays on screen, flagged as stale.
    expect(hook.result.current.query.data).toBe(firstPage);
    expect(hook.result.current.query.isPlaceholderData).toBe(true);
    expect(hook.result.current.query.isPending).toBe(false);

    await act(async () => {
      release();
      await gate;
    });
    await waitFor(() => {
      expect(hook.result.current.query.isPlaceholderData).toBe(false);
    });
    expect(hook.result.current.query.data?.page).toBe(2);
    expect(hook.result.current.query.data?.items[0]).toEqual({ id: 51 });
  });

  it('caches each page under its own key', async () => {
    serveThings();
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });
    await act(async () => {
      hook.result.current.pagination.setPage(2);
      await Promise.resolve();
    });
    await waitFor(() => {
      expect(hook.result.current.query.data?.page).toBe(2);
    });

    const keys = hook.queryClient
      .getQueryCache()
      .findAll({ queryKey: ['things'] })
      .map((query) => query.queryKey);
    expect(keys).toHaveLength(2);
    expect(keys).toContainEqual([
      'things',
      'list',
      {
        page: { page: 2, page_size: 50, sort_by: 'created_at', sort_direction: 'desc' },
        filters: {},
      },
    ]);
    // Nothing secret reaches a key.
    expect(JSON.stringify(keys)).not.toContain(mockBackend.csrf);
  });

  it('refetches with the filter and returns to page 1', async () => {
    serveThings();
    const hook = await renderHookInRouter(useThings, {
      as: ADMIN_IDENTITY,
      path: '/list?page=2',
    });
    await waitFor(() => {
      expect(hook.result.current.query.data?.page).toBe(2);
    });
    await act(async () => {
      hook.result.current.filters.setFilters({ status: 'disabled' });
      await Promise.resolve();
    });
    await waitFor(() => {
      expect(lastQuery().get('status')).toBe('disabled');
    });
    expect(lastQuery().get('page')).toBe('1');
  });

  it.each([
    ['invalid_request', 400],
    ['not_found', 404],
    ['rate_limited', 429],
  ])('surfaces %s as an ApiError without retrying', async (code, status) => {
    server.use(
      http.get(apiPath('/things'), ({ request }) => {
        mockBackend.record(request);
        return apiErrorResponse(status, code, `mock ${code}`);
      }),
    );
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.isError).toBe(true);
    });
    const error = hook.result.current.query.error;
    expect(error).toBeInstanceOf(ApiError);
    expect(error?.code).toBe(code);
    expect(error?.status).toBe(status);
    expect(mockBackend.requestsTo('GET', THINGS)).toHaveLength(1);
  });

  it('retries a network error once, then surfaces network_error', async () => {
    server.use(
      http.get(apiPath('/things'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.error();
      }),
    );
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(
      () => {
        expect(hook.result.current.query.isError).toBe(true);
      },
      { timeout: 4000 },
    );
    expect(hook.result.current.query.error?.code).toBe('network_error');
    expect(hook.result.current.query.error?.status).toBe(0);
    expect(mockBackend.requestsTo('GET', THINGS)).toHaveLength(2);
  });

  it('surfaces a malformed envelope as invalid_response', async () => {
    server.use(
      http.get(apiPath('/things'), () =>
        HttpResponse.json({ items: [], total: 0, offset: 0, limit: 50 }),
      ),
    );
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.isError).toBe(true);
    });
    expect(hook.result.current.query.error?.code).toBe('invalid_response');
  });

  it('aborts the in-flight request when the list unmounts', async () => {
    let release: () => void = () => undefined;
    const gate = new Promise<void>((resolve) => {
      release = resolve;
    });
    const signals: AbortSignal[] = [];
    server.use(
      http.get(apiPath('/things'), async ({ request }) => {
        mockBackend.record(request);
        signals.push(request.signal);
        await gate;
        return HttpResponse.json({ items: [], total: 0, page: 1, page_size: 50 });
      }),
    );
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(signals).toHaveLength(1);
    });
    expect(signals[0]?.aborted).toBe(false);

    hook.unmount();
    await waitFor(() => {
      expect(signals[0]?.aborted).toBe(true);
    });
    release();
  });

  it('does not fetch while disabled', async () => {
    serveThings();
    const hook = await renderHookInRouter(
      () => ({
        ...usePagedQuery<Thing>({
          scope: ['things', 'list'],
          path: '/things',
          page: { page: 1, page_size: 50 },
          enabled: false,
        }),
      }),
      { as: ADMIN_IDENTITY },
    );
    expect(hook.result.current.fetchStatus).toBe('idle');
    expect(mockBackend.requestsTo('GET', THINGS)).toHaveLength(0);
  });

  it('purges list caches on logout', async () => {
    serveThings();
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
      expect(hook.result.current.auth.status).toBe('authenticated');
    });
    expect(
      hook.queryClient.getQueryCache().findAll({ queryKey: ['things'] }),
    ).toHaveLength(1);

    // Stop observing first, as leaving the protected shell does.
    const { auth } = hook.result.current;
    const { queryClient } = hook;
    hook.unmount();
    await act(async () => {
      await auth.logout();
    });

    expect(queryClient.getQueryCache().findAll({ queryKey: ['things'] })).toEqual(
      [],
    );
    expect(queryClient.getQueryData(['auth', 'me'])).toBeNull();
  });

  it('purges list caches when a request answers 401', async () => {
    serveThings();
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });
    const firstKey = hook.queryClient
      .getQueryCache()
      .findAll({ queryKey: ['things'] })[0]?.queryKey;

    mockBackend.expireSession();
    await act(async () => {
      hook.result.current.pagination.setPage(2);
      await Promise.resolve();
    });
    await waitFor(() => {
      expect(hook.result.current.auth.status).toBe('anonymous');
    });
    // The page-1 data fetched under the old session is gone.
    expect(hook.queryClient.getQueryData(firstKey ?? [])).toBeUndefined();
  });
});

describe('usePagedQuery: rate limiting (429 rate_limited)', () => {
  it('never retries a 429 on its own', () => {
    const limited = new ApiError(429, 'rate_limited', 'too many requests');
    expect(isRetryableApiError(limited)).toBe(false);
    expect(retryRead(0, limited)).toBe(false);
    expect(retryRead(1, limited)).toBe(false);
    // Offered to the operator as a manual retry instead.
    expect(describeApiError(limited)).toMatchObject({
      title: 'Too many requests',
      retryable: true,
    });
    expect(describeApiError(limited).message).toMatch(/try again/i);
  });

  it('reports a 429 on the first load at once, with its request id', async () => {
    serveThings();
    mockBackend.rateLimitReads();
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });

    await waitFor(() => {
      expect(hook.result.current.query.isError).toBe(true);
    });
    const { error, data, failureCount } = hook.result.current.query;
    expect(error?.code).toBe('rate_limited');
    expect(error?.status).toBe(429);
    expect(error?.requestId).toMatch(/^req_test_\d+$/);
    expect(data).toBeUndefined();
    // The error state is final after a single request: nothing was retried.
    expect(failureCount).toBe(1);
    expect(mockBackend.requestsTo('GET', THINGS)).toHaveLength(1);
  });

  it('keeps the rows when a background refetch is rate limited, then recovers on retry', async () => {
    serveThings();
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });
    const shown = hook.result.current.query.data;
    expect(shown?.items).toHaveLength(50);

    mockBackend.rateLimitReads();
    await act(async () => {
      await hook.result.current.query.refetch();
    });
    await waitFor(() => {
      expect(hook.result.current.query.error?.code).toBe('rate_limited');
    });
    // The failed refetch did not replace the page that was on screen.
    expect(hook.result.current.query.data).toBe(shown);
    expect(hook.result.current.query.isRefetchError).toBe(true);
    expect(hook.result.current.query.isFetching).toBe(false);
    expect(mockBackend.requestsTo('GET', THINGS)).toHaveLength(2);

    mockBackend.rateLimitReads(0);
    await act(async () => {
      await hook.result.current.query.refetch();
    });
    await waitFor(() => {
      expect(hook.result.current.query.error).toBeNull();
    });
    expect(hook.result.current.query.isSuccess).toBe(true);
    expect(hook.result.current.query.data?.items).toHaveLength(50);
    expect(mockBackend.requestsTo('GET', THINGS)).toHaveLength(3);
  });

  it('reports a 429 for the next page without retrying; the retry then loads it', async () => {
    serveThings();
    const hook = await renderHookInRouter(useThings, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });

    mockBackend.rateLimitReads();
    act(() => {
      hook.result.current.pagination.setPage(2);
    });
    await waitFor(() => {
      expect(hook.result.current.query.error?.code).toBe('rate_limited');
    });
    // A new request has no data of its own once it failed; keeping the
    // rows on screen is the table's job (see PaginatedTable.test.tsx).
    expect(hook.result.current.query.data).toBeUndefined();
    expect(mockBackend.requestsTo('GET', THINGS)).toHaveLength(2);

    mockBackend.rateLimitReads(0);
    await act(async () => {
      await hook.result.current.query.refetch();
    });
    await waitFor(() => {
      expect(hook.result.current.query.data?.page).toBe(2);
    });
    expect(hook.result.current.query.error).toBeNull();
    expect(hook.result.current.query.data?.items[0]).toEqual({ id: 51 });
    expect(mockBackend.requestsTo('GET', THINGS)).toHaveLength(3);
  });
});

describe('useTimeRangeQuery', () => {
  interface Overview {
    range: { from: number; to: number; bucket: string };
  }

  function useOverview() {
    const dateRange = useDateRange();
    const query = useTimeRangeQuery<Overview>({
      scope: ['analytics', 'overview'],
      path: '/analytics/overview',
      dateRange: dateRange.dateRange,
    });
    return { dateRange, query: { ...query } };
  }

  function serveOverview() {
    server.use(
      http.get(apiPath('/analytics/overview'), ({ request }) => {
        mockBackend.record(request);
        const rejection = rejectUnlessAuthorized(request);
        if (rejection !== null) {
          return rejection;
        }
        const url = new URL(request.url);
        const from = Number(url.searchParams.get('from'));
        const to = Number(url.searchParams.get('to'));
        const bucket = url.searchParams.get('bucket') ?? '';
        if (!['hour', 'day', 'week'].includes(bucket) || from > to) {
          return apiErrorResponse(400, 'invalid_request', 'Invalid range');
        }
        return HttpResponse.json({ range: { from, to, bucket } });
      }),
    );
  }

  function lastOverviewQuery(): URLSearchParams {
    const seen = mockBackend.requestsTo(
      'GET',
      '/admin/api/v1/analytics/overview',
    );
    return new URLSearchParams(seen[seen.length - 1]?.path.split('?')[1] ?? '');
  }

  it('sends from/to as epoch seconds with bucket and timezone', async () => {
    serveOverview();
    const before = Math.floor(Date.now() / 1000);
    const hook = await renderHookInRouter(useOverview, {
      as: ADMIN_IDENTITY,
      path: '/list?range=7d&tz=utc',
    });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });
    const sent = lastOverviewQuery();
    expect([...sent.keys()].sort()).toEqual(['bucket', 'from', 'timezone', 'to']);
    expect(sent.get('bucket')).toBe('day');
    expect(sent.get('timezone')).toBe('UTC');
    const to = Number(sent.get('to'));
    expect(to).toBeGreaterThanOrEqual(before);
    expect(Number(sent.get('from'))).toBe(to - 7 * SECONDS_PER_DAY);

    // The key holds the selection, not the moving timestamps.
    expect(
      hook.queryClient
        .getQueryCache()
        .findAll({ queryKey: ['analytics'] })
        .map((query) => query.queryKey),
    ).toEqual([
      ['analytics', 'overview', { range: presetDateRange('7d', 'utc') }],
    ]);
  });

  it('never sends a minute bucket or an over-long range from a hostile URL', async () => {
    serveOverview();
    const hook = await renderHookInRouter(useOverview, {
      as: ADMIN_IDENTITY,
      path: '/list?range=custom&from=2001-01-01&to=2026-01-01&bucket=minute&tz=utc',
    });
    await waitFor(() => {
      expect(hook.result.current.query.isSuccess).toBe(true);
    });
    const sent = lastOverviewQuery();
    expect(sent.get('bucket')).toBe('week');
    expect(
      Number(sent.get('to')) - Number(sent.get('from')),
    ).toBeLessThanOrEqual(366 * SECONDS_PER_DAY);
  });

  it('keeps the previous result while a new range loads, then refetches', async () => {
    serveOverview();
    const hook = await renderHookInRouter(useOverview, { as: ADMIN_IDENTITY });
    await waitFor(() => {
      expect(hook.result.current.query.data?.range.bucket).toBe('hour');
    });
    await act(async () => {
      hook.result.current.dateRange.setPreset('30d');
      await Promise.resolve();
    });
    await waitFor(() => {
      expect(hook.result.current.query.data?.range.bucket).toBe('day');
    });
    expect(hook.result.current.query.isPlaceholderData).toBe(false);
  });
});
