import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import { fetchMe } from './authApi';
import {
  apiClient,
  ApiError,
  hasCsrfToken,
  parseRetryAfter,
  setCsrfToken,
  setUnauthorizedHandler,
} from './apiClient';
import { apiPath } from '../test/msw/handlers';
import {
  ADMIN_IDENTITY,
  apiErrorResponse,
  mockBackend,
  rejectUnlessAuthorized,
  unknownRouteResponse,
  unsupportedMediaTypeResponse,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';

const THINGS = '/admin/api/v1/things';

/** A guarded scratch resource accepting every method. */
function useThingsHandlers() {
  server.use(
    http.all(apiPath('/things'), ({ request }) => {
      mockBackend.record(request);
      return (
        rejectUnlessAuthorized(request) ?? HttpResponse.json({ ok: true })
      );
    }),
  );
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

describe('apiClient CSRF and request shape', () => {
  it.each(['post', 'put', 'patch', 'delete'] as const)(
    'attaches the auth.me CSRF token and JSON content type on %s',
    async (method) => {
      useThingsHandlers();
      mockBackend.signIn(ADMIN_IDENTITY);
      await fetchMe();

      await expect(apiClient[method](`/things`, { a: 1 })).resolves.toEqual({
        ok: true,
      });

      const [seen] = mockBackend.requestsTo(method.toUpperCase(), THINGS);
      expect(seen?.headers.get('X-CSRF-Token')).toBe(mockBackend.csrf);
      expect(seen?.headers.get('Content-Type')).toBe('application/json');
    },
  );

  it('sends no CSRF header and no content type on GET', async () => {
    useThingsHandlers();
    mockBackend.signIn(ADMIN_IDENTITY);
    await fetchMe();

    await apiClient.get('/things');

    const [seen] = mockBackend.requestsTo('GET', THINGS);
    expect(seen).toBeDefined();
    expect(seen?.headers.has('X-CSRF-Token')).toBe(false);
    expect(seen?.headers.has('Content-Type')).toBe(false);
    const [me] = mockBackend.requestsTo('GET', '/admin/api/v1/auth/me');
    expect(me?.headers.has('X-CSRF-Token')).toBe(false);
  });

  it('is refused with csrf_failed when no token has been loaded', async () => {
    useThingsHandlers();
    mockBackend.signIn(ADMIN_IDENTITY);

    const error = await caught(apiClient.post('/things', {}));

    expect(error.status).toBe(403);
    expect(error.code).toBe('csrf_failed');
    const [seen] = mockBackend.requestsTo('POST', THINGS);
    expect(seen?.headers.has('X-CSRF-Token')).toBe(false);
  });

  it('uses same-origin relative URLs with same-origin credentials', async () => {
    useThingsHandlers();
    mockBackend.signIn(ADMIN_IDENTITY);
    const fetchSpy = vi.spyOn(globalThis, 'fetch');

    await apiClient.get('/things', {
      query: { page: 2, q: 'a b', skip: undefined, none: null },
    });

    expect(fetchSpy).toHaveBeenCalledTimes(1);
    const [url, init] = fetchSpy.mock.calls[0] ?? [];
    expect(url).toBe('/admin/api/v1/things?page=2&q=a+b');
    expect(init?.credentials).toBe('same-origin');
    expect(init?.body).toBeUndefined();
  });

  it.each(['//evil.example/x', 'https://evil.example/x', 'things', '/../x'])(
    'rejects the non-API path %s without issuing a request',
    async (path) => {
      const fetchSpy = vi.spyOn(globalThis, 'fetch');
      await expect(apiClient.get(path)).rejects.toThrow(/relative API path/);
      expect(fetchSpy).not.toHaveBeenCalled();
    },
  );

  it('returns undefined for a 204 response', async () => {
    server.use(
      http.delete(
        apiPath('/things'),
        () => new HttpResponse(null, { status: 204 }),
      ),
    );
    await expect(apiClient.delete('/things')).resolves.toBeUndefined();
  });
});

describe('apiClient error envelope', () => {
  it('parses {error:{code,message,request_id}} into an ApiError', async () => {
    server.use(
      http.get(apiPath('/things'), () =>
        apiErrorResponse(400, 'invalid_request', 'limit must be 1..500'),
      ),
    );

    const error = await caught(apiClient.get('/things'));

    expect(error.status).toBe(400);
    expect(error.code).toBe('invalid_request');
    expect(error.message).toBe('limit must be 1..500');
    expect(error.requestId).toMatch(/^req_test_/);
  });

  it('carries Retry-After (whole seconds) of a 429, and only a sane one', async () => {
    let retryAfter: string | null = '29';
    server.use(
      http.get(apiPath('/things'), () => {
        const response = apiErrorResponse(
          429,
          'rate_limited',
          'too many requests',
        );
        if (retryAfter !== null) {
          response.headers.set('Retry-After', retryAfter);
        }
        return response;
      }),
    );

    const limited = await caught(apiClient.get('/things'));
    expect(limited.code).toBe('rate_limited');
    expect(limited.retryAfterSeconds).toBe(29);

    for (const value of [
      null,
      '',
      '-1',
      '1.5',
      'soon',
      'Wed, 02 Dec 2026 10:00:00 GMT',
      '999999',
    ]) {
      retryAfter = value;
      expect(
        (await caught(apiClient.get('/things'))).retryAfterSeconds,
        String(value),
      ).toBeUndefined();
    }
    expect(parseRetryAfter(' 7 ')).toBe(7);
    expect(parseRetryAfter('0')).toBe(0);
  });

  it('surfaces 415 unsupported_media_type from the session middleware', async () => {
    // The real listener answers a mutating request without a JSON content
    // type with 415 (checked after the session, before CSRF).
    useThingsHandlers();
    mockBackend.signIn(ADMIN_IDENTITY);
    await fetchMe();
    const response = await fetch(THINGS, {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain' },
      body: 'x',
    });
    expect(response.status).toBe(415);

    server.use(
      http.post(apiPath('/things'), () => unsupportedMediaTypeResponse()),
    );
    const error = await caught(apiClient.post('/things', {}));
    expect(error.status).toBe(415);
    expect(error.code).toBe('unsupported_media_type');
  });

  it('derives unsupported_media_type from a bare 415', async () => {
    server.use(
      http.post(apiPath('/things'), () => new HttpResponse('', { status: 415 })),
    );
    const error = await caught(apiClient.post('/things', {}));
    expect(error.code).toBe('unsupported_media_type');
  });

  it('gets 404 not_found for an unknown route when signed in, 401 when not', async () => {
    const onUnauthorized = vi.fn();
    setUnauthorizedHandler(onUnauthorized);
    server.use(http.get(apiPath('/nope'), () => unknownRouteResponse()));

    mockBackend.signIn(ADMIN_IDENTITY);
    const found = await caught(apiClient.get('/nope'));
    expect(found.status).toBe(404);
    expect(found.code).toBe('not_found');
    expect(onUnauthorized).not.toHaveBeenCalled();

    mockBackend.expireSession();
    const anonymous = await caught(apiClient.get('/nope'));
    expect(anonymous.status).toBe(401);
    expect(anonymous.code).toBe('not_authenticated');
    expect(onUnauthorized).toHaveBeenCalledTimes(1);
  });

  it('falls back to a status-derived code for a non-envelope body', async () => {
    server.use(
      http.get(
        apiPath('/things'),
        () => new HttpResponse('<html>bad gateway</html>', { status: 502 }),
      ),
    );

    const error = await caught(apiClient.get('/things'));

    expect(error.status).toBe(502);
    expect(error.code).toBe('http_error');
    expect(error.message).not.toContain('html');
    expect(error.requestId).toBeUndefined();
  });

  it('maps a transport failure to network_error', async () => {
    server.use(http.get(apiPath('/things'), () => HttpResponse.error()));

    const error = await caught(apiClient.get('/things'));

    expect(error.status).toBe(0);
    expect(error.code).toBe('network_error');
  });

  it('reports invalid_response for an unparsable success body', async () => {
    server.use(
      http.get(apiPath('/things'), () => new HttpResponse('not json')),
    );

    const error = await caught(apiClient.get('/things'));

    expect(error.code).toBe('invalid_response');
  });
});

describe('apiClient 401 handling', () => {
  it('invokes the unauthorized handler on a 401 from any call', async () => {
    useThingsHandlers();
    const onUnauthorized = vi.fn();
    setUnauthorizedHandler(onUnauthorized);

    const error = await caught(apiClient.get('/things'));

    expect(error.status).toBe(401);
    expect(error.code).toBe('not_authenticated');
    expect(onUnauthorized).toHaveBeenCalledTimes(1);
  });

  it('does not invoke it for other failures', async () => {
    server.use(
      http.get(apiPath('/things'), () =>
        apiErrorResponse(403, 'not_authorized', 'forbidden'),
      ),
    );
    const onUnauthorized = vi.fn();
    setUnauthorizedHandler(onUnauthorized);

    await caught(apiClient.get('/things'));

    expect(onUnauthorized).not.toHaveBeenCalled();
  });
});

describe('authApi.fetchMe', () => {
  it('returns the user without the CSRF token and holds the token', async () => {
    mockBackend.signIn(ADMIN_IDENTITY);

    const user = await fetchMe();

    expect(user).toEqual({
      username: 'alice',
      role: 'admin',
      permissions: ADMIN_IDENTITY.permissions,
    });
    expect(JSON.stringify(user)).not.toContain(mockBackend.csrf);
    expect(hasCsrfToken()).toBe(true);
  });

  it('returns null and forgets the token on 401', async () => {
    setCsrfToken('stale');

    await expect(fetchMe()).resolves.toBeNull();
    expect(hasCsrfToken()).toBe(false);
  });

  it('fails closed on a 200 that is not the identity payload', async () => {
    server.use(
      http.get(apiPath('/auth/me'), () =>
        HttpResponse.json({ username: 'alice', role: 'admin' }),
      ),
    );

    const error = await caught(fetchMe());

    expect(error.code).toBe('invalid_response');
    expect(hasCsrfToken()).toBe(false);
  });
});
