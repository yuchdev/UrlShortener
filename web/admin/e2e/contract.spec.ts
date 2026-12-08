import { randomBytes } from 'node:crypto';

import type { APIRequestContext, APIResponse } from '@playwright/test';

import {
  API,
  appUrl,
  backend,
  identityBudgetUrl,
  identityRateLimit,
  SKIP_DESCRIPTION,
} from './env';
import { expect, SESSION_COOKIE, SKIP_SUITE, test } from './fixtures';
import { leaksOf } from './leaks';
import {
  activeAdmins,
  AUDIT,
  createUser,
  expectApiError,
  freshPassphrase,
  listUsers,
  loginStatus,
  mutationHeaders,
  patchRole,
  postReset,
  postUser,
  postUserAction,
  signInAdminApi,
  signInApiAs,
  uniqueName,
  USERS,
  type Session,
  type TestUser,
  type UserSummary,
} from './users';

/**
 * The HTTP contract the SPA is written against, pinned on the real admin
 * listener (ADR 0004 §2/§4/§5/§7). `src/api/apiClient.ts`,
 * `src/api/authApi.ts` and the MSW mocks in `src/test/msw/` assume exactly
 * these statuses, headers and bodies; if one of these tests fails, the
 * frontend's mocks no longer describe the backend.
 *
 * No browser involved: plain HTTP through Playwright's request context
 * (each test gets a fresh cookie jar).
 *
 * Since Task 07.0 this also pins the console-user routes and the audit
 * log: exact key sets, statuses, codes and the messages the console
 * interprets. The users those tests create are this file's own (`ct-*`,
 * see `users.ts`); the seeded admin is never changed.
 *
 * Since Task 05.0 it pins the identity explorer routes as well (the last
 * block): against a server that holds no identity rows yet, which is the
 * state of every server until the tracking writer of Task 06.0 exists.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const HEX_64 = /^[0-9a-f]{64}$/;
const JSON_TYPE = { 'Content-Type': 'application/json' };

/** `auth.me` hints of the read-only role, in the server's order. */
const READ_ONLY_PERMISSIONS = [
  'analytics:read',
  'url_pairs:read',
  'settings:read',
  'exports:create_aggregate',
];

/**
 * `auth.me` hints of the admin role: the read-only ones, then what only
 * an admin has - the identity explorer and the audit log among them.
 */
const ADMIN_PERMISSIONS = [
  ...READ_ONLY_PERMISSIONS,
  'url_pairs:write',
  'visitor_profiles:read',
  'fingerprints:read',
  'ips:read',
  'exports:create_raw',
  'console_users:manage',
  'audit_log:read',
];

interface Identity {
  username: string;
  role: string;
  permissions: string[];
  csrf_token: string;
}

/** Asserts the single error envelope `{error:{code,message,request_id}}`. */
async function expectError(
  response: APIResponse,
  status: number,
  code: string,
): Promise<{ message: string }> {
  expect(response.status()).toBe(status);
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
  expect(body.error.code).toBe(code);
  expect(body.error.request_id).not.toBe('');
  expect(response.headers()['x-request-id']).toBe(body.error.request_id);
  return { message: body.error.message };
}

function postLogin(
  request: APIRequestContext,
  username: string,
  passphrase: string,
): Promise<APIResponse> {
  return request.post(appUrl(`${API}/auth/login`), {
    headers: JSON_TYPE,
    data: { username, password: passphrase },
  });
}

/** Signs the seeded admin in; the context keeps the session cookie. */
async function signIn(request: APIRequestContext): Promise<{
  identity: Identity;
  setCookie: string;
}> {
  const { username, passphrase } = backend();
  const response = await postLogin(request, username, passphrase);
  expect(response.status()).toBe(200);
  return {
    identity: (await response.json()) as Identity,
    setCookie: response.headers()['set-cookie'] ?? '',
  };
}

test.describe('auth/login', () => {
  test('success: 200 identity body and the session cookie', async ({
    request,
  }) => {
    const { username } = backend();
    const { identity, setCookie } = await signIn(request);

    expect(Object.keys(identity).sort()).toEqual([
      'csrf_token',
      'permissions',
      'role',
      'username',
    ]);
    expect(identity.username).toBe(username);
    expect(identity.role).toBe('admin');
    expect(identity.permissions).toEqual(ADMIN_PERMISSIONS);
    expect(identity.csrf_token).toMatch(HEX_64);

    expect(setCookie).toMatch(
      /^admin_session=[0-9a-f]{64}; HttpOnly; SameSite=Strict; Path=\/admin; Max-Age=\d+$/,
    );
    // The raw session token never appears in the body.
    const token = /^admin_session=([0-9a-f]{64})/.exec(setCookie)?.[1] ?? '';
    expect(token).toMatch(HEX_64);
    expect(JSON.stringify(identity)).not.toContain(token);
    expect(identity.csrf_token).not.toBe(token);
  });

  test('rejected credentials are one indistinguishable 401', async ({
    request,
  }) => {
    const { username } = backend();
    const wrong = ['not', 'the', 'right', 'one'].join('-');

    // Wrong secret and unknown user must be byte-for-byte the same answer
    // apart from the request id, so a caller cannot enumerate usernames.
    const wrongSecret = await postLogin(request, username, wrong);
    const unknownUser = await postLogin(request, 'nobody', wrong);

    const messages = new Set<string>();
    for (const response of [wrongSecret, unknownUser]) {
      const { message } = await expectError(response, 401, 'not_authenticated');
      messages.add(message);
      expect(response.headers()['set-cookie']).toBeUndefined();
    }
    expect([...messages]).toEqual(['invalid credentials']);
  });

  test('malformed login requests are a generic 401 with no cookie', async ({
    request,
  }) => {
    const wrong = ['not', 'the', 'right', 'one'].join('-');

    // Request-shape errors: none of these can match an account, so their
    // wording says nothing about which usernames exist.
    const overLong = await postLogin(request, 'u'.repeat(600), wrong);
    const emptyFields = await postLogin(request, '', '');
    const malformed = await request.post(appUrl(`${API}/auth/login`), {
      headers: JSON_TYPE,
      data: '{not json',
    });

    for (const response of [overLong, emptyFields, malformed]) {
      await expectError(response, 401, 'not_authenticated');
      expect(response.headers()['set-cookie']).toBeUndefined();
    }
  });

  test('a non-JSON content type is 415 unsupported_media_type', async ({
    request,
  }) => {
    const { username } = backend();
    const asText = await request.post(appUrl(`${API}/auth/login`), {
      headers: { 'Content-Type': 'text/plain' },
      data: JSON.stringify({ username, password: 'x' }),
    });
    await expectError(asText, 415, 'unsupported_media_type');

    const asForm = await request.post(appUrl(`${API}/auth/login`), {
      form: { username, password: 'x' },
    });
    await expectError(asForm, 415, 'unsupported_media_type');
  });

  test('a charset parameter on the JSON content type is accepted', async ({
    request,
  }) => {
    const { username, passphrase } = backend();
    const response = await request.post(appUrl(`${API}/auth/login`), {
      headers: { 'Content-Type': 'application/json; charset=utf-8' },
      data: JSON.stringify({ username, password: passphrase }),
    });
    expect(response.status()).toBe(200);
  });
});

test.describe('auth/me', () => {
  test('anonymous: 401 not_authenticated', async ({ request }) => {
    const response = await request.get(appUrl(`${API}/auth/me`));
    await expectError(response, 401, 'not_authenticated');
  });

  test('authenticated: the same identity and CSRF token as login', async ({
    request,
  }) => {
    const { identity } = await signIn(request);

    const response = await request.get(appUrl(`${API}/auth/me`));

    expect(response.status()).toBe(200);
    expect(response.headers()['cache-control']).toBe('no-store');
    expect((await response.json()) as Identity).toEqual(identity);
  });
});

test.describe('auth/logout', () => {
  test('without or with a bad CSRF token: 403 csrf_failed, session kept', async ({
    request,
  }) => {
    await signIn(request);

    const missing = await request.post(appUrl(`${API}/auth/logout`), {
      headers: JSON_TYPE,
    });
    await expectError(missing, 403, 'csrf_failed');

    const bad = await request.post(appUrl(`${API}/auth/logout`), {
      headers: { ...JSON_TYPE, 'X-CSRF-Token': 'f'.repeat(64) },
    });
    await expectError(bad, 403, 'csrf_failed');

    expect((await request.get(appUrl(`${API}/auth/me`))).status()).toBe(200);
  });

  test('without a JSON content type: 415, checked before CSRF', async ({
    request,
  }) => {
    const { identity } = await signIn(request);

    const noType = await request.post(appUrl(`${API}/auth/logout`), {
      headers: { 'X-CSRF-Token': identity.csrf_token },
    });
    await expectError(noType, 415, 'unsupported_media_type');

    const noTypeNoCsrf = await request.post(appUrl(`${API}/auth/logout`));
    await expectError(noTypeNoCsrf, 415, 'unsupported_media_type');

    expect((await request.get(appUrl(`${API}/auth/me`))).status()).toBe(200);
  });

  test('anonymous: 401 not_authenticated', async ({ request }) => {
    const response = await request.post(appUrl(`${API}/auth/logout`), {
      headers: JSON_TYPE,
    });
    await expectError(response, 401, 'not_authenticated');
  });

  test('with CSRF and no body (what the SPA sends): 204, cookie cleared', async ({
    request,
  }) => {
    const { identity, setCookie } = await signIn(request);
    const token = /^admin_session=([0-9a-f]{64})/.exec(setCookie)?.[1] ?? '';

    const response = await request.post(appUrl(`${API}/auth/logout`), {
      headers: { ...JSON_TYPE, 'X-CSRF-Token': identity.csrf_token },
    });

    expect(response.status()).toBe(204);
    expect(await response.text()).toBe('');
    expect(response.headers()['set-cookie']).toBe(
      'admin_session=; HttpOnly; SameSite=Strict; Path=/admin; Max-Age=0',
    );
    await expectError(
      await request.get(appUrl(`${API}/auth/me`)),
      401,
      'not_authenticated',
    );
    // Revoked server-side: the old token is dead even when replayed.
    await expectError(
      await request.get(appUrl(`${API}/auth/me`), {
        headers: { Cookie: `${SESSION_COOKIE}=${token}` },
      }),
      401,
      'not_authenticated',
    );
  });

  test('with CSRF and an empty JSON body: 204 as well', async ({ request }) => {
    const { identity } = await signIn(request);

    const response = await request.post(appUrl(`${API}/auth/logout`), {
      headers: { ...JSON_TYPE, 'X-CSRF-Token': identity.csrf_token },
      data: {},
    });

    expect(response.status()).toBe(204);
  });
});

test.describe('routing and Host handling', () => {
  test('an unknown API route is 401 anonymously and 404 not_found signed in', async ({
    request,
  }) => {
    await expectError(
      await request.get(appUrl(`${API}/no-such-route`)),
      401,
      'not_authenticated',
    );

    await signIn(request);
    await expectError(
      await request.get(appUrl(`${API}/no-such-route`)),
      404,
      'not_found',
    );
  });

  test('a foreign Host header is refused even with a valid session', async ({
    request,
  }) => {
    const { passphrase, username, port } = backend();
    await signIn(request);
    const foreign = { Host: 'evil.example.com' };

    await expectError(
      await request.get(appUrl(`${API}/auth/me`), { headers: foreign }),
      401,
      'not_authenticated',
    );
    await expectError(
      await request.post(appUrl(`${API}/auth/login`), {
        headers: { ...JSON_TYPE, ...foreign },
        data: { username, password: passphrase },
      }),
      401,
      'not_authenticated',
    );
    await expectError(
      await request.get(appUrl('/admin/'), { headers: foreign }),
      404,
      'not_found',
    );
    // A loopback name with the wrong port is foreign too.
    await expectError(
      await request.get(appUrl(`${API}/auth/me`), {
        headers: { Host: `127.0.0.1:${String(port + 1)}` },
      }),
      401,
      'not_authenticated',
    );
  });

  test('localhost:<port> is an accepted Host alongside 127.0.0.1:<port>', async ({
    request,
  }) => {
    const { port } = backend();
    await signIn(request);

    const response = await request.get(appUrl(`${API}/auth/me`), {
      headers: { Host: `localhost:${String(port)}` },
    });

    expect(response.status()).toBe(200);
  });

  test('static files: index.html is no-cache with the CSP, bundles are immutable', async ({
    request,
  }) => {
    const index = await request.get(appUrl('/admin/'));
    expect(index.status()).toBe(200);
    expect(index.headers()['content-type']).toContain('text/html');
    expect(index.headers()['cache-control']).toBe('no-cache');
    expect(index.headers()['x-frame-options']).toBe('DENY');
    expect(index.headers()['x-content-type-options']).toBe('nosniff');
    expect(index.headers()['content-security-policy']).toContain(
      "script-src 'self'",
    );

    const html = await index.text();
    const assets = [...html.matchAll(/(?:src|href)="(\/admin\/assets\/[^"]+)"/g)]
      .map((match) => match[1])
      .filter((path): path is string => path !== undefined);
    expect(assets.length).toBeGreaterThan(0);
    for (const asset of assets) {
      const response = await request.get(appUrl(asset));
      expect(response.status(), asset).toBe(200);
      expect(response.headers()['cache-control'], asset).toBe(
        'public, max-age=31536000, immutable',
      );
    }

    const missing = await request.get(appUrl('/admin/assets/no-such-file.js'));
    expect(missing.status()).toBe(404);
  });
});

/**
 * Task 07.0: roles, console users and the audit log.
 *
 * Every test opens sessions of its own (their budgets - 120 reads and 30
 * mutations per minute - are per session, and a refused mutation counts)
 * and disposes them.
 */
test.describe('console users and the audit log', () => {
  const url = appUrl;
  let newContext: () => Promise<APIRequestContext>;
  const sessions: Session[] = [];

  test.beforeAll(({ playwright }) => {
    newContext = () => playwright.request.newContext();
  });

  test.afterEach(async () => {
    await Promise.all(sessions.splice(0).map((session) => session.api.dispose()));
  });

  /** A fresh Admin session, disposed after the test. */
  async function adminSession(): Promise<Session> {
    const session = await signInAdminApi(newContext, url);
    sessions.push(session);
    return session;
  }

  /** A fresh session of a user, disposed after the test. */
  async function sessionOf(user: TestUser): Promise<Session> {
    const session = await signInApiAs(
      newContext,
      url,
      user.username,
      user.passphrase,
    );
    sessions.push(session);
    return session;
  }

  const meStatus = async (session: Session): Promise<number> =>
    (await session.api.get(url(`${API}/auth/me`))).status();

  const RFC3339_SECONDS = /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/;
  const OPAQUE_ID = /^[0-9a-f]{32}$/;
  const LAST_ADMIN = 'cannot disable or demote the last active admin';

  test.describe('roles', () => {
    test('a read-only user: role `read-only` and exactly the four read hints', async () => {
      const admin = await adminSession();
      const reader = await createUser(admin, url, 'ct-reader');
      const session = await sessionOf(reader);

      expect(session.identity).toEqual({
        username: reader.username,
        role: 'read-only',
        permissions: READ_ONLY_PERMISSIONS,
      });
      const me = await session.api.get(url(`${API}/auth/me`));
      expect(me.status()).toBe(200);
      const identity = (await me.json()) as Identity;
      expect(Object.keys(identity).sort()).toEqual([
        'csrf_token',
        'permissions',
        'role',
        'username',
      ]);
      expect(identity.permissions).toEqual(READ_ONLY_PERMISSIONS);
      // None of the Admin-only areas is hinted at.
      for (const hint of [
        'visitor_profiles:read',
        'fingerprints:read',
        'ips:read',
        'audit_log:read',
        'console_users:manage',
        'url_pairs:write',
        'exports:create_raw',
      ]) {
        expect(identity.permissions).not.toContain(hint);
        expect(ADMIN_PERMISSIONS).toContain(hint);
      }
    });
  });

  test.describe('GET /console-users', () => {
    test('envelope and the exact key set of a user summary', async () => {
      const admin = await adminSession();
      const signedIn = await createUser(admin, url, 'ct-seen');
      const never = await createUser(admin, url, 'ct-unseen');
      await sessionOf(signedIn);

      const response = await admin.api.get(url(`${USERS}?page_size=500`));
      expect(response.status()).toBe(200);
      expect(response.headers()['cache-control']).toBe('no-store');
      const body = (await response.json()) as {
        items: Record<string, unknown>[];
        total: number;
        page: number;
        page_size: number;
      };
      expect(Object.keys(body).sort()).toEqual([
        'items',
        'page',
        'page_size',
        'total',
      ]);
      expect([body.page, body.page_size]).toEqual([1, 500]);
      expect(body.items).toHaveLength(body.total);

      for (const item of body.items) {
        const keys = Object.keys(item).sort();
        // `last_login_at` is omitted - not null - until the first sign-in.
        expect([
          ['created_at', 'role', 'status', 'username'],
          ['created_at', 'last_login_at', 'role', 'status', 'username'],
        ]).toContainEqual(keys);
        expect(['admin', 'read-only']).toContain(item.role);
        expect(['active', 'disabled']).toContain(item.status);
        expect(item.created_at).toMatch(RFC3339_SECONDS);
        if ('last_login_at' in item) {
          expect(item.last_login_at).toMatch(RFC3339_SECONDS);
        }
      }
      const find = (name: string) =>
        body.items.find((item) => item.username === name);
      expect(Object.keys(find(signedIn.username) ?? {})).toContain(
        'last_login_at',
      );
      expect(Object.keys(find(never.username) ?? {})).not.toContain(
        'last_login_at',
      );
      expect(find(backend().username)).toMatchObject({
        role: 'admin',
        status: 'active',
      });
      // No hash, no opaque id, no credential - under any name.
      expect(leaksOf(body, [signedIn.passphrase, never.passphrase])).toEqual([]);
      expect(JSON.stringify(body)).not.toMatch(/"(id|password|hash|salt)[a-z_]*"/i);
    });

    test('pages and sorts on the server; the default order is oldest first', async () => {
      const admin = await adminSession();
      await createUser(admin, url, 'ct-sort');
      const page = async (query: string) => {
        const response = await admin.api.get(url(`${USERS}${query}`));
        expect(response.status(), query).toBe(200);
        return (await response.json()) as {
          items: UserSummary[];
          total: number;
          page: number;
          page_size: number;
        };
      };

      const everyone = await page('?page_size=500');
      const created = everyone.items.map((user) => user.created_at);
      expect(created).toEqual([...created].sort());
      expect(everyone.items[0]?.username).toBe(backend().username);
      expect((await page('')).page_size).toBe(50);

      const names = everyone.items.map((user) => user.username).sort();
      const ascending = await page(
        '?sort_by=username&sort_direction=asc&page_size=500',
      );
      expect(ascending.items.map((user) => user.username)).toEqual(names);
      const descending = await page(
        '?sort_by=username&sort_direction=desc&page_size=500',
      );
      expect(descending.items.map((user) => user.username)).toEqual(
        [...names].reverse(),
      );

      const second = await page(
        '?sort_by=username&sort_direction=asc&page_size=1&page=2',
      );
      expect([second.page, second.page_size, second.total]).toEqual([
        2,
        1,
        everyone.total,
      ]);
      expect(second.items.map((user) => user.username)).toEqual([names[1]]);
      // Past the end: an empty page, not an error.
      const beyond = await page('?page_size=1&page=9999');
      expect([beyond.items, beyond.total]).toEqual([[], everyone.total]);
      // An oversized page is capped, not refused.
      expect((await page('?page_size=1000')).page_size).toBe(500);
    });

    test('refuses anything it does not declare', async () => {
      const admin = await adminSession();
      for (const [query, message] of [
        ['?sort_by=username', 'sort_by and sort_direction must be supplied together'],
        ['?sort_direction=asc', 'sort_by and sort_direction must be supplied together'],
        ['?sort_by=role&sort_direction=asc', 'invalid sort_by'],
        ['?sort_by=last_login_at&sort_direction=asc', 'invalid sort_by'],
        ['?sort_by=username&sort_direction=up', 'sort_direction must be asc or desc'],
        ['?status=active', 'unknown query parameter: status'],
        ['?q=admin', 'unknown query parameter: q'],
        ['?page=1&page=2', 'duplicate query parameter: page'],
        ['?page=0', 'page must be an integer >= 1'],
        ['?page_size=0', 'page_size must be an integer >= 1'],
      ] as const) {
        expect(
          await expectApiError(
            await admin.api.get(url(`${USERS}${query}`)),
            400,
            'invalid_request',
          ),
          query,
        ).toBe(message);
      }
      // No other method on the collection or on a user.
      const headers = mutationHeaders(admin);
      for (const response of [
        await admin.api.put(url(USERS), { headers, data: {} }),
        await admin.api.delete(url(USERS), { headers, data: {} }),
        await admin.api.get(url(`${USERS}/${backend().username}`)),
        await admin.api.delete(url(`${USERS}/${backend().username}`), {
          headers,
          data: {},
        }),
      ]) {
        await expectApiError(response, 405, 'method_not_allowed');
      }
    });
  });

  test.describe('user.create', () => {
    test('200 with the summary; a username that exists or existed is 409 slug_conflict', async () => {
      const admin = await adminSession();
      const user: TestUser = {
        username: uniqueName('ct-new'),
        passphrase: freshPassphrase(),
        role: 'read-only',
      };
      const created = await postUser(admin, url, user);
      expect(created.status()).toBe(200);
      expect(created.headers()['cache-control']).toBe('no-store');
      const summary = (await created.json()) as UserSummary;
      expect(Object.keys(summary).sort()).toEqual([
        'created_at',
        'role',
        'status',
        'username',
      ]);
      expect(summary).toMatchObject({
        username: user.username,
        role: 'read-only',
        status: 'active',
      });
      expect(summary.created_at).toMatch(RFC3339_SECONDS);
      expect(leaksOf(summary, [user.passphrase])).toEqual([]);

      const other = freshPassphrase();
      const taken = async (name: string): Promise<void> => {
        const message = await expectApiError(
          await postUser(admin, url, {
            username: name,
            passphrase: other,
            role: 'admin',
          }),
          409,
          'slug_conflict',
        );
        expect(message).toBe('username already exists');
      };
      await taken(user.username);
      // Uniqueness ignores letter case ...
      await taken(user.username.toUpperCase());
      // ... and a disabled user's name is not free either.
      expect(
        (await postUserAction(admin, url, user.username, 'disable')).status(),
      ).toBe(200);
      await taken(user.username);
      // The refused attempts changed nothing: the first password stands.
      expect(
        (await postUserAction(admin, url, user.username, 'enable')).status(),
      ).toBe(200);
      expect(await loginStatus(newContext, url, user.username, other)).toBe(401);
      expect(
        await loginStatus(newContext, url, user.username, user.passphrase),
      ).toBe(200);
    });

    test('an upper-case username is stored lower-cased', async () => {
      const admin = await adminSession();
      const typed = uniqueName('CT-Mixed.Case');
      const entry = freshPassphrase();
      const created = await postUser(admin, url, {
        username: typed,
        passphrase: entry,
        role: 'read-only',
      });
      expect(created.status()).toBe(200);
      expect(((await created.json()) as UserSummary).username).toBe(
        typed.toLowerCase(),
      );
      expect(await loginStatus(newContext, url, typed.toLowerCase(), entry)).toBe(
        200,
      );
    });

    test('the password is 12 to 1024 bytes: both ends are accepted', async () => {
      const admin = await adminSession();
      for (const length of [12, 1024]) {
        const user: TestUser = {
          username: uniqueName(`ct-len${String(length)}`),
          passphrase: freshPassphrase().repeat(50).slice(0, length),
          role: 'read-only',
        };
        expect(user.passphrase).toHaveLength(length);
        expect((await postUser(admin, url, user)).status(), String(length)).toBe(
          200,
        );
        expect(
          await loginStatus(newContext, url, user.username, user.passphrase),
        ).toBe(200);
      }
    });

    test('a refused field is 400 invalid_request naming the field, never the value', async () => {
      const admin = await adminSession();
      const entry = freshPassphrase();
      const name = uniqueName('ct-bad');
      const before = (await listUsers(admin, url)).length;
      const send = (data: unknown) =>
        admin.api.post(url(USERS), { headers: mutationHeaders(admin), data });
      const body = (username: string, secret: string, role?: string) => ({
        username,
        password: secret,
        ...(role === undefined ? {} : { role }),
      });

      const cases: [string, unknown, string][] = [
        ['2 characters', body('ab', entry, 'read-only'), 'username'],
        ['a blank', body('has space', entry, 'read-only'), 'username'],
        ['a leading dot', body('.dot-first', entry, 'read-only'), 'username'],
        ['a slash', body('a/b-slash', entry, 'read-only'), 'username'],
        ['reserved: enable', body('enable', entry, 'read-only'), 'username'],
        ['reserved: disable', body('disable', entry, 'read-only'), 'username'],
        ['reserved: reset-password', body('reset-password', entry, 'read-only'), 'username'],
        ['65 characters', body('a'.repeat(65), entry, 'read-only'), 'username: too_long'],
        ['11 bytes', body(name, entry.slice(0, 11), 'read-only'), 'password'],
        ['1025 bytes', body(name, entry.repeat(50).slice(0, 1025), 'read-only'), 'password: too_long'],
        ['an unknown role', body(name, entry, 'superuser'), 'role: not_in_enum'],
        ['the registry name of a role', body(name, entry, 'user'), 'role: not_in_enum'],
        ['no role', body(name, entry), 'role: missing'],
        ['an undeclared member', { ...body(name, entry, 'read-only'), is_admin: true }, 'is_admin: unknown'],
        ['an array', [], 'request body must be a JSON object'],
        ['not JSON', '{not json', 'request body must be a JSON object'],
      ];
      for (const [what, data, message] of cases) {
        const refused = await send(data);
        const said = await expectApiError(refused, 400, 'invalid_request');
        expect(said, what).toBe(message);
        // The message names a field; the body repeats nothing of the request.
        expect(leaksOf(await refused.json(), [entry, entry.slice(0, 11)]), what).toEqual(
          [],
        );
      }
      expect((await listUsers(admin, url)).length).toBe(before);
    });

    test('needs a session, a JSON content type and the CSRF token, in that order', async () => {
      const admin = await adminSession();
      const user: TestUser = {
        username: uniqueName('ct-guard'),
        passphrase: freshPassphrase(),
        role: 'read-only',
      };
      const data = {
        username: user.username,
        password: user.passphrase,
        role: user.role,
      };
      const anonymous = await newContext();
      try {
        await expectError(
          await anonymous.post(url(USERS), { headers: JSON_TYPE, data }),
          401,
          'not_authenticated',
        );
      } finally {
        await anonymous.dispose();
      }
      await expectError(
        await admin.api.post(url(USERS), {
          headers: { 'Content-Type': 'text/plain', 'X-CSRF-Token': admin.csrf },
          data: JSON.stringify(data),
        }),
        415,
        'unsupported_media_type',
      );
      await expectError(
        await admin.api.post(url(USERS), { headers: JSON_TYPE, data }),
        403,
        'csrf_failed',
      );
      await expectError(
        await admin.api.post(url(USERS), {
          headers: { ...JSON_TYPE, 'X-CSRF-Token': 'f'.repeat(64) },
          data,
        }),
        403,
        'csrf_failed',
      );
      expect(
        (await listUsers(admin, url)).some(
          (entry) => entry.username === user.username,
        ),
      ).toBe(false);
    });
  });

  test.describe('user.set_role, user.disable, user.enable, user.reset_password', () => {
    test('each answers 200 with the changed summary and nothing else', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-life');
      const next = freshPassphrase();
      const summary = async (response: APIResponse): Promise<UserSummary> => {
        expect(response.status()).toBe(200);
        const body = (await response.json()) as UserSummary;
        expect(
          Object.keys(body)
            .filter((key) => key !== 'last_login_at')
            .sort(),
        ).toEqual(['created_at', 'role', 'status', 'username']);
        expect(body.username).toBe(user.username);
        expect(leaksOf(body, [user.passphrase, next])).toEqual([]);
        return body;
      };

      expect(
        await summary(await postUserAction(admin, url, user.username, 'disable')),
      ).toMatchObject({ status: 'disabled', role: 'read-only' });
      // Idempotent: disabling a disabled user is not an error.
      expect(
        await summary(await postUserAction(admin, url, user.username, 'disable')),
      ).toMatchObject({ status: 'disabled' });
      expect(
        await summary(await postUserAction(admin, url, user.username, 'enable')),
      ).toMatchObject({ status: 'active' });
      expect(
        await summary(await postUserAction(admin, url, user.username, 'enable')),
      ).toMatchObject({ status: 'active' });
      try {
        expect(
          await summary(await patchRole(admin, url, user.username, 'admin')),
        ).toMatchObject({ role: 'admin', status: 'active' });
      } finally {
        expect(
          await summary(await patchRole(admin, url, user.username, 'read-only')),
        ).toMatchObject({ role: 'read-only' });
      }
      expect(
        await summary(await postReset(admin, url, user.username, next)),
      ).toMatchObject({ role: 'read-only', status: 'active' });
    });

    test('an unknown user is 404; a malformed name, body or member is 400', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-shape');
      const entry = freshPassphrase();
      const headers = mutationHeaders(admin);
      const nobody = uniqueName('ct-nobody');

      for (const response of [
        await patchRole(admin, url, nobody, 'admin'),
        await postUserAction(admin, url, nobody, 'disable'),
        await postUserAction(admin, url, nobody, 'enable'),
        await postReset(admin, url, nobody, entry),
      ]) {
        expect(await expectApiError(response, 404, 'not_found')).toBe(
          'user not found',
        );
      }

      // The `{username}` segment has the username grammar - decoded once,
      // lower case only, no separator, no reserved word.
      for (const segment of [
        user.username.toUpperCase(),
        'a%2Fb',
        'ab',
        'enable',
        `${user.username}%00`,
      ]) {
        expect(
          await expectApiError(
            await admin.api.post(url(`${USERS}/${segment}/disable`), {
              headers,
              data: {},
            }),
            400,
            'invalid_request',
          ),
          segment,
        ).toBe('invalid username');
      }

      const at = (suffix: string) => url(`${USERS}/${user.username}${suffix}`);
      for (const [what, response, message] of [
        ['role: junk', await admin.api.patch(at(''), { headers, data: { role: 'owner' } }), 'role: not_in_enum'],
        ['role: missing', await admin.api.patch(at(''), { headers, data: {} }), 'role: missing'],
        ['role + extra', await admin.api.patch(at(''), { headers, data: { role: 'admin', status: 'disabled' } }), 'status: unknown'],
        ['reset: missing', await admin.api.post(at('/reset-password'), { headers, data: {} }), 'password: missing'],
        ['reset: short', await admin.api.post(at('/reset-password'), { headers, data: { password: entry.slice(0, 11) } }), 'password'],
        ['reset: long', await admin.api.post(at('/reset-password'), { headers, data: { password: entry.repeat(50).slice(0, 1025) } }), 'password: too_long'],
        ['disable: no body', await admin.api.post(at('/disable'), { headers }), 'request body must be a JSON object'],
        ['enable: no body', await admin.api.post(at('/enable'), { headers }), 'request body must be a JSON object'],
        ['disable: extra', await admin.api.post(at('/disable'), { headers, data: { reason: 'x' } }), 'reason: unknown'],
      ] as const) {
        expect(
          await expectApiError(response, 400, 'invalid_request'),
          what,
        ).toBe(message);
      }

      // Nothing of that changed the user.
      expect(
        (await listUsers(admin, url)).find(
          (entryUser) => entryUser.username === user.username,
        ),
      ).toMatchObject({ role: 'read-only', status: 'active' });
      expect(
        await loginStatus(newContext, url, user.username, user.passphrase),
      ).toBe(200);
    });

    test('disable revokes every session and blocks sign-in; enable restores sign-in only', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-off');
      const first = await sessionOf(user);
      const second = await sessionOf(user);
      expect([await meStatus(first), await meStatus(second)]).toEqual([200, 200]);

      expect(
        (await postUserAction(admin, url, user.username, 'disable')).status(),
      ).toBe(200);
      expect([await meStatus(first), await meStatus(second)]).toEqual([401, 401]);
      expect(
        await loginStatus(newContext, url, user.username, user.passphrase),
      ).toBe(401);

      expect(
        (await postUserAction(admin, url, user.username, 'enable')).status(),
      ).toBe(200);
      // No session comes back ...
      expect([await meStatus(first), await meStatus(second)]).toEqual([401, 401]);
      // ... but a new one can be opened.
      expect(await meStatus(await sessionOf(user))).toBe(200);
    });

    test('a password reset revokes every session and retires the old password', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-rekey');
      const next = freshPassphrase();
      const first = await sessionOf(user);
      const second = await sessionOf(user);

      expect((await postReset(admin, url, user.username, next)).status()).toBe(
        200,
      );
      expect([await meStatus(first), await meStatus(second)]).toEqual([401, 401]);
      expect(
        await loginStatus(newContext, url, user.username, user.passphrase),
      ).toBe(401);
      expect(await loginStatus(newContext, url, user.username, next)).toBe(200);
      // The admin who did it is still signed in.
      expect(await meStatus(admin)).toBe(200);
    });

    test('a role change revokes every session, and the next one has the new role', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-rank');
      const before = await sessionOf(user);
      try {
        expect(
          (await patchRole(admin, url, user.username, 'admin')).status(),
        ).toBe(200);
        expect(await meStatus(before)).toBe(401);
        const promoted = await sessionOf(user);
        expect(promoted.identity.role).toBe('admin');
        expect(promoted.identity.permissions).toEqual(ADMIN_PERMISSIONS);
        expect((await promoted.api.get(url(USERS))).status()).toBe(200);

        expect(
          (await patchRole(admin, url, user.username, 'read-only')).status(),
        ).toBe(200);
        // Not merely downgraded: signed out.
        expect(await meStatus(promoted)).toBe(401);
        const demoted = await sessionOf(user);
        expect(demoted.identity.permissions).toEqual(READ_ONLY_PERMISSIONS);
        await expectApiError(
          await demoted.api.get(url(USERS)),
          403,
          'not_authorized',
        );
      } finally {
        await patchRole(admin, url, user.username, 'read-only');
      }
    });

    test('a password with characters JSON escapes can be set, used and reset', async () => {
      const admin = await adminSession();
      // A quote, a backslash, a tab, a newline, a control character and a
      // non-ASCII letter: on the wire all but the last are JSON escapes.
      // What the server stores must be what a login sends, decoded the
      // same way on both routes.
      const tricky = (salt: string): string =>
        `q"uote\\back\ttab\nline\u0001ctl-é-${salt}`;
      const user: TestUser = {
        username: uniqueName('ct-escape'),
        passphrase: tricky(freshPassphrase()),
        role: 'read-only',
      };
      expect((await postUser(admin, url, user)).status()).toBe(200);
      const session = await sessionOf(user);
      expect(session.identity.username).toBe(user.username);
      // The escapes are decoded, not kept: their literal spelling is a
      // different password.
      for (const wrong of [
        user.passphrase.replace('\t', '\\t'),
        user.passphrase.replace('\n', '\\n'),
        user.passphrase.replace('\u0001', '\\u0001'),
        user.passphrase.replace('\t', ' '),
        user.passphrase.replace('\\', ''),
      ]) {
        expect(wrong).not.toBe(user.passphrase);
        expect(await loginStatus(newContext, url, user.username, wrong)).toBe(
          401,
        );
      }
      // The same through a reset.
      const next = tricky(freshPassphrase());
      expect(
        (await postReset(admin, url, user.username, next)).status(),
      ).toBe(200);
      expect(
        await loginStatus(newContext, url, user.username, user.passphrase),
      ).toBe(401);
      expect(await loginStatus(newContext, url, user.username, next)).toBe(200);
      // Neither secret is in the log.
      const log = await admin.api.get(
        url(`${AUDIT}?user=${user.username}&page_size=500`),
      );
      expect(leaksOf(await log.json(), [user.passphrase, next])).toEqual([]);
    });

    test('setting the role a user already has is accepted and revokes nothing', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-same');
      const session = await sessionOf(user);
      for (let attempt = 0; attempt < 2; attempt += 1) {
        const response = await patchRole(admin, url, user.username, 'read-only');
        expect(response.status()).toBe(200);
        expect(((await response.json()) as UserSummary).role).toBe('read-only');
        // Still signed in, still read-only.
        expect(await meStatus(session)).toBe(200);
      }
      // A real change still signs the user out - and back again.
      try {
        expect(
          (await patchRole(admin, url, user.username, 'admin')).status(),
        ).toBe(200);
        expect(await meStatus(session)).toBe(401);
        const promoted = await sessionOf(user);
        expect(
          (await patchRole(admin, url, user.username, 'admin')).status(),
        ).toBe(200);
        expect(await meStatus(promoted)).toBe(200);
      } finally {
        await patchRole(admin, url, user.username, 'read-only');
      }
    });

    test('the last active admin cannot be disabled or demoted', async () => {
      const admin = await adminSession();
      const { username } = backend();
      // Were another admin active, the requests below would succeed and
      // lock the whole suite out: check first.
      expect(await activeAdmins(admin, url)).toEqual([username]);

      expect(
        await expectApiError(
          await postUserAction(admin, url, username, 'disable'),
          400,
          'invalid_request',
        ),
      ).toBe(LAST_ADMIN);
      expect(
        await expectApiError(
          await patchRole(admin, url, username, 'read-only'),
          400,
          'invalid_request',
        ),
      ).toBe(LAST_ADMIN);
      // A disabled second admin does not count as one.
      const spare = await createUser(admin, url, 'ct-spare', 'admin');
      expect(
        (await postUserAction(admin, url, spare.username, 'disable')).status(),
      ).toBe(200);
      expect(await activeAdmins(admin, url)).toEqual([username]);
      expect(
        await expectApiError(
          await postUserAction(admin, url, username, 'disable'),
          400,
          'invalid_request',
        ),
      ).toBe(LAST_ADMIN);

      expect(await meStatus(admin)).toBe(200);
      expect(await activeAdmins(admin, url)).toEqual([username]);
    });
  });

  test.describe('GET /audit-log', () => {
    interface AuditRow {
      occurred_at: number;
      console_user: string;
      transport: string;
      action: string;
      target_type?: string;
      target_id?: string;
      result: string;
      request_id?: string;
      fields: string[];
      source_present: boolean;
    }
    interface AuditPage {
      items: AuditRow[];
      total: number;
      page: number;
      page_size: number;
    }

    const REQUIRED = [
      'action',
      'console_user',
      'fields',
      'occurred_at',
      'result',
      'source_present',
      'transport',
    ];
    const OPTIONAL = ['request_id', 'target_id', 'target_type'];

    async function read(session: Session, query = ''): Promise<AuditPage> {
      const response = await session.api.get(url(`${AUDIT}${query}`));
      expect(response.status(), `audit-log${query}`).toBe(200);
      expect(response.headers()['cache-control']).toBe('no-store');
      return (await response.json()) as AuditPage;
    }

    test('envelope, the exact key set of a row, newest first, no hash and no secret', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-audited');
      const next = freshPassphrase();
      await sessionOf(user);
      expect((await postReset(admin, url, user.username, next)).status()).toBe(
        200,
      );

      const body = await read(admin, '?page_size=500');
      expect(Object.keys(body).sort()).toEqual([
        'items',
        'page',
        'page_size',
        'total',
      ]);
      expect([body.page, body.page_size]).toEqual([1, 500]);
      expect(body.items.length).toBe(Math.min(body.total, 500));
      expect(body.items.length).toBeGreaterThan(0);

      for (const row of body.items) {
        const keys = Object.keys(row);
        for (const key of REQUIRED) {
          expect(keys, `required member ${key}`).toContain(key);
        }
        for (const key of keys) {
          expect([...REQUIRED, ...OPTIONAL], `member ${key}`).toContain(key);
        }
        expect(Number.isInteger(row.occurred_at)).toBe(true);
        expect(typeof row.console_user).toBe('string');
        expect(typeof row.transport).toBe('string');
        expect(row.action).not.toBe('');
        expect(row.result).not.toBe('');
        expect(typeof row.source_present).toBe('boolean');
        expect(Array.isArray(row.fields)).toBe(true);
        // Argument NAMES: identifiers, never a value.
        for (const name of row.fields) {
          expect(name).toMatch(/^[a-z][a-z0-9_]{0,63}$/);
        }
        // An absent optional member is omitted, never null or empty.
        for (const key of OPTIONAL) {
          if (key in row) {
            expect(typeof row[key as keyof AuditRow]).toBe('string');
            expect(row[key as keyof AuditRow]).not.toBe('');
          }
        }
      }
      // Newest first (the order inside one second is pinned further down).
      const times = body.items.map((row) => row.occurred_at);
      expect(times).toEqual([...times].sort((left, right) => right - left));
      // Presence of a source only: no `source_ip_hash`, no digest - and
      // none of the passwords that went through `user.*` or the login.
      expect(
        leaksOf(body, [user.passphrase, next, backend().passphrase]),
      ).toEqual([]);
      expect(JSON.stringify(body)).not.toContain('source_ip');
    });

    test('the two writers: transport rows about a session, command rows about a target', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-rows');
      const wrong = freshPassphrase();
      expect(await loginStatus(newContext, url, user.username, wrong)).toBe(401);
      const theirs = await sessionOf(user);
      await expectApiError(
        await patchRole(theirs, url, user.username, 'admin'),
        403,
        'not_authorized',
      );
      expect(
        (
          await theirs.api.post(url(`${API}/auth/logout`), {
            headers: mutationHeaders(theirs),
          })
        ).status(),
      ).toBe(204);

      const mine = await read(admin, `?user=${user.username}&page_size=500`);
      const only = (action: string): AuditRow => {
        const rows = mine.items.filter((row) => row.action === action);
        expect(rows, action).toHaveLength(1);
        return rows[0] as AuditRow;
      };
      // Sign-in rows: a session, a recorded peer, nothing else.
      for (const [action, result] of [
        ['login.failure', 'failure'],
        ['login.success', 'success'],
        ['logout', 'success'],
      ] as const) {
        expect(only(action)).toEqual({
          occurred_at: expect.any(Number),
          console_user: user.username,
          transport: 'admin',
          action,
          target_type: 'session',
          result,
          fields: [],
          source_present: true,
        });
      }
      // A refused command: the names of what was sent, no target.
      expect(only('user.set_role')).toEqual({
        occurred_at: expect.any(Number),
        console_user: user.username,
        transport: 'admin',
        action: 'user.set_role',
        result: 'not_authorized',
        fields: ['role'],
        source_present: false,
      });

      // An accepted command: the target is an opaque id - not the name -
      // and `username`, the addressing argument, is not among the fields.
      const created = (
        await read(admin, '?action=user.create&result=ok&page_size=500')
      ).items;
      expect(created.length).toBeGreaterThan(0);
      for (const row of created) {
        expect(Object.keys(row).sort()).toEqual([
          'action',
          'console_user',
          'fields',
          'occurred_at',
          'result',
          'source_present',
          'target_id',
          'transport',
        ]);
        expect(row.target_id).toMatch(OPAQUE_ID);
        expect(row.fields).toEqual(['password', 'role']);
        expect(row.source_present).toBe(false);
      }
      expect(
        (await read(admin, `?target_id=${user.username}`)).total,
        'a username is not a target id',
      ).toBe(0);

      // The seeded admin was created on the command line, before any HTTP.
      expect(
        (await read(admin, '?action=admin.create_first_admin')).items,
      ).toEqual([
        {
          occurred_at: expect.any(Number),
          console_user: backend().username,
          transport: 'cli',
          action: 'admin.create_first_admin',
          target_type: 'user',
          target_id: backend().username,
          result: 'success',
          fields: [],
          source_present: false,
        },
      ]);
    });

    test('accepts a closed parameter set; sort_by is refused whatever its value', async () => {
      const admin = await adminSession();
      const now = Math.floor(Date.now() / 1000);
      for (const [query, message] of [
        ['?sort_by=occurred_at', 'sort_by and sort_direction must be supplied together'],
        ['?sort_direction=desc', 'sort_by and sort_direction must be supplied together'],
        ['?sort_by=occurred_at&sort_direction=desc', 'invalid sort_by'],
        ['?sort_by=action&sort_direction=asc', 'invalid sort_by'],
        ['?bucket=day', 'unknown query parameter: bucket'],
        ['?timezone=utc', 'unknown query parameter: timezone'],
        ['?q=login', 'unknown query parameter: q'],
        ['?console_user=x', 'unknown query parameter: console_user'],
        ['?user=a&user=b', 'duplicate query parameter: user'],
        ['?page=0', 'page must be an integer >= 1'],
        ['?page_size=0', 'page_size must be an integer >= 1'],
        ['?from=10&to=5', 'from must not be after to'],
        ['?from=abc', 'invalid value for parameter: from'],
        ['?from=-1', 'invalid value for parameter: from'],
        ['?to=4000000001', 'invalid value for parameter: to'],
        [`?from=${String(now - 367 * 86_400)}&to=${String(now)}`, 'range exceeds 366 days'],
        [`?user=${'u'.repeat(129)}`, 'invalid value for parameter: user'],
        ['?action=a%09b', 'invalid value for parameter: action'],
        ['?target_id=a%7Fb', 'invalid value for parameter: target_id'],
        // A NUL never gets as far as the filter.
        ['?target_id=a%00b', 'malformed query string'],
      ] as const) {
        expect(
          await expectApiError(
            await admin.api.get(url(`${AUDIT}${query}`)),
            400,
            'invalid_request',
          ),
          query,
        ).toBe(message);
      }
      // The limits themselves are inside.
      await read(admin, `?from=${String(now - 366 * 86_400)}&to=${String(now)}`);
      await read(admin, '?from=0');
      await read(admin, '?to=4000000000');
      await read(admin, `?user=${'u'.repeat(128)}`);
      expect((await read(admin, '?page_size=1000')).page_size).toBe(500);
      // Past the end: an empty page - up to the offset cap of 1,000,000.
      expect((await read(admin, '?page=999')).items).toEqual([]);
      expect(
        await expectApiError(
          await admin.api.get(url(`${AUDIT}?page=99999`)),
          400,
          'invalid_request',
        ),
      ).toBe('page is out of range');

      const post = await admin.api.post(url(AUDIT), {
        headers: mutationHeaders(admin),
        data: {},
      });
      await expectApiError(post, 405, 'method_not_allowed');
      expect(post.headers().allow).toBe('GET');
    });

    test('filters match the whole value exactly; from and to bound the time', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-filter');
      const started = Math.floor(Date.now() / 1000);
      await sessionOf(user);

      const exact = await read(admin, `?user=${user.username}`);
      expect(exact.items.map((row) => row.action)).toEqual(['login.success']);
      for (const miss of [
        user.username.slice(0, -1),
        user.username.toUpperCase(),
        `${user.username}%20`,
        `%20${user.username}`,
      ]) {
        expect((await read(admin, `?user=${miss}`)).total, miss).toBe(0);
      }
      // An empty value is a value: it matches only an empty field.
      expect(
        (await read(admin, '?action=')).items.map((row) => row.action),
      ).toEqual([]);

      // All five filters at once, and each narrows.
      const combined = await read(
        admin,
        `?user=${user.username}&action=login.success&result=success&target_type=session`,
      );
      expect(combined.total).toBe(1);
      expect(
        (await read(admin, `?user=${user.username}&result=failure`)).total,
      ).toBe(0);
      for (const row of (await read(admin, '?target_type=session&page_size=500'))
        .items) {
        expect(row.target_type).toBe('session');
      }
      for (const row of (await read(admin, '?result=not_authorized&page_size=500'))
        .items) {
        expect(row.result).toBe('not_authorized');
      }

      // Both ends of the range are inclusive.
      const at = exact.items[0]?.occurred_at ?? 0;
      expect(at).toBeGreaterThanOrEqual(started - 1);
      const inRange = `?user=${user.username}&from=${String(at)}&to=${String(at)}`;
      expect((await read(admin, inRange)).total).toBe(1);
      expect(
        (await read(admin, `?user=${user.username}&to=${String(at - 1)}`)).total,
      ).toBe(0);
      expect(
        (await read(admin, `?user=${user.username}&from=${String(at + 1)}`)).total,
      ).toBe(0);
      expect((await read(admin, `?from=${String(at + 3600)}`)).total).toBe(0);
    });

    test('pages are stable and disjoint', async () => {
      const admin = await adminSession();
      const now = Math.floor(Date.now() / 1000);
      // A fixed window: rows written from now on stay out of it.
      const window = `from=${String(now - 3600)}&to=${String(now - 1)}`;
      const all = await read(admin, `?${window}&page_size=500`);
      expect(all.total).toBeGreaterThan(6);
      const key = (row: AuditRow): string => JSON.stringify(row);

      const paged: string[] = [];
      for (let number = 1; number <= 3; number += 1) {
        const page = await read(
          admin,
          `?${window}&page_size=2&page=${String(number)}`,
        );
        expect([page.page, page.page_size, page.total]).toEqual([
          number,
          2,
          all.total,
        ]);
        expect(page.items).toHaveLength(2);
        paged.push(...page.items.map(key));
      }
      expect(paged).toEqual(all.items.slice(0, 6).map(key));
      // Asked again, the same page is the same page.
      expect(
        (await read(admin, `?${window}&page_size=2&page=2`)).items.map(key),
      ).toEqual(paged.slice(2, 4));
    });

    test('rows of one second are newest first too: the reverse of the order they were written in', async () => {
      const admin = await adminSession();
      const user = await createUser(admin, url, 'ct-order');
      const theirs = await sessionOf(user);
      const headers = mutationHeaders(theirs);
      const target = `${USERS}/${user.username}`;
      // Six refusals in a row, each a different action; they take a few
      // milliseconds, so most of them share a second.
      const steps: [string, () => Promise<APIResponse>][] = [
        ['audit.read', () => theirs.api.get(url(AUDIT))],
        [
          'user.set_role',
          () => theirs.api.patch(url(target), { headers, data: { role: 'admin' } }),
        ],
        [
          'user.disable',
          () => theirs.api.post(url(`${target}/disable`), { headers, data: {} }),
        ],
        [
          'user.enable',
          () => theirs.api.post(url(`${target}/enable`), { headers, data: {} }),
        ],
        ['visitor.list', () => theirs.api.get(url(`${API}/visitor-profiles`))],
        ['ip.list', () => theirs.api.get(url(`${API}/ips`))],
      ];
      for (const [, send] of steps) {
        expect((await send()).status()).toBe(403);
      }
      const rows = (await read(admin, `?user=${user.username}&page_size=500`))
        .items;
      expect(rows.map((row) => row.action)).toEqual([
        ...steps.map(([action]) => action).reverse(),
        'login.success',
      ]);
      const times = rows.map((row) => row.occurred_at);
      expect(times).toEqual([...times].sort((left, right) => right - left));
      // Paging cuts the same order.
      const paged = [
        ...(await read(admin, `?user=${user.username}&page_size=4&page=1`)).items,
        ...(await read(admin, `?user=${user.username}&page_size=4&page=2`)).items,
      ];
      expect(paged.map((row) => row.action)).toEqual(
        rows.map((row) => row.action),
      );
    });

    test('a request refused on a valid session names that session\'s user', async () => {
      // On the fourth backend: these rows are bounded to one per peer and
      // reason per minute, every request of a run comes from 127.0.0.1,
      // and the other backends see CSRF refusals from other tests - the
      // row of the window could be theirs. Nothing else is refused there.
      const quiet = identityBudgetUrl;
      const admin = await signInAdminApi(newContext, quiet);
      sessions.push(admin);
      const user = await createUser(admin, quiet, 'ct-refused');
      const theirs = await signInApiAs(
        newContext,
        quiet,
        user.username,
        user.passphrase,
      );
      sessions.push(theirs);
      const body = { role: 'admin' };
      const target = quiet(`${USERS}/${user.username}`);
      // No CSRF token, and a non-JSON content type.
      await expectApiError(
        await theirs.api.patch(target, { headers: JSON_TYPE, data: body }),
        403,
        'csrf_failed',
      );
      await expectApiError(
        await theirs.api.patch(target, {
          headers: { 'Content-Type': 'text/plain', 'X-CSRF-Token': theirs.csrf },
          data: JSON.stringify(body),
        }),
        415,
        'unsupported_media_type',
      );
      const response = await admin.api.get(
        quiet(`${AUDIT}?user=${user.username}&action=permission_denied`),
      );
      expect(response.status()).toBe(200);
      const rows = ((await response.json()) as AuditPage).items;
      // The session's user - not empty, as it was before the fix.
      expect(rows.map((row) => row.result).sort()).toEqual([
        'csrf_failed',
        'unsupported_media_type',
      ]);
      for (const row of rows) {
        expect(row).toEqual({
          occurred_at: expect.any(Number),
          console_user: user.username,
          transport: 'admin',
          action: 'permission_denied',
          target_type: 'session',
          result: row.result,
          fields: [],
          source_present: true,
        });
      }
      // Nothing was changed by the refused requests.
      expect(
        (await listUsers(admin, quiet)).find(
          (entry) => entry.username === user.username,
        )?.role,
      ).toBe('read-only');
    });

    test('reading the log is itself on record: one audit.read per session and window', async () => {
      const first = await adminSession();
      const { username } = backend();
      const count = async (session: Session): Promise<number> =>
        (await read(session, `?action=audit.read&user=${username}&result=ok`))
          .total;

      // The row is written after the answer is built: the first read of a
      // session does not see its own row, the second does - and no read
      // after that adds another.
      const before = await count(first);
      expect(await count(first)).toBe(before + 1);
      expect(await count(first)).toBe(before + 1);
      await read(first, '?page_size=10');
      expect(await count(first)).toBe(before + 1);

      // A second session of the same admin gets a row of its own.
      const second = await adminSession();
      expect(await count(second)).toBe(before + 1);
      expect(await count(second)).toBe(before + 2);
      expect(await count(first)).toBe(before + 2);

      // A refused read is on record too - once - and a malformed one
      // (answered 400 before the log is touched) is not.
      const reader = await createUser(first, url, 'ct-peek');
      const theirs = await sessionOf(reader);
      for (let attempt = 0; attempt < 3; attempt += 1) {
        await expectApiError(
          await theirs.api.get(url(AUDIT)),
          403,
          'not_authorized',
        );
      }
      await expectApiError(
        await theirs.api.get(url(`${AUDIT}?bucket=day`)),
        400,
        'invalid_request',
      );
      const refused = await read(first, `?user=${reader.username}&action=audit.read`);
      expect(refused.items).toEqual([
        {
          occurred_at: expect.any(Number),
          console_user: reader.username,
          transport: 'admin',
          action: 'audit.read',
          target_type: 'audit_log',
          result: 'not_authorized',
          fields: [],
          // The peer is recorded (as a keyed digest that never leaves the
          // server): all the answer says is that there is one.
          source_present: true,
        },
      ]);
      // The same holds for the served reads.
      const served = await read(
        first,
        `?action=audit.read&user=${username}&result=ok&page_size=500`,
      );
      expect(served.items.length).toBeGreaterThan(0);
      expect(served.items.every((row) => row.source_present)).toBe(true);
    });

    test('a spent read budget is 429 rate_limited with Retry-After', async () => {
      const admin = await adminSession();
      let limited: APIResponse | undefined;
      let served = 0;
      for (let attempt = 0; attempt < 200 && limited === undefined; attempt += 1) {
        const response = await admin.api.get(url(`${AUDIT}?page_size=1`));
        if (response.status() === 429) {
          limited = response;
        } else {
          expect(response.status()).toBe(200);
          served += 1;
        }
      }
      expect(limited, 'the budget was spent within 200 reads').toBeDefined();
      // The login and nothing else came before: the budget is 120 reads.
      expect(served).toBe(120);
      if (limited !== undefined) {
        expect(await expectApiError(limited, 429, 'rate_limited')).toBe(
          'too many requests',
        );
        const wait = Number(limited.headers()['retry-after']);
        expect(Number.isInteger(wait)).toBe(true);
        expect(wait).toBeGreaterThan(0);
        expect(wait).toBeLessThanOrEqual(60);
      }
      // Another session of the same admin has a budget of its own.
      await read(await adminSession(), '?page_size=1');
    });
  });
});

/**
 * The identity explorer (Task 05.0): fifteen `GET` routes over visitor
 * profiles, fingerprints and coarse IP networks.
 *
 * Nothing writes identity rows yet - the tracking writer is Task 06.0 -
 * so on this server every list is EMPTY. What is pinned here is therefore
 * everything that does not need a row: the envelope, the closed parameter
 * sets, the `{id}` grammar, the order of the checks, the Admin-only rule,
 * the separate rate budget and the bounded, values-free read audit. The
 * key sets of populated rows are pinned by the backend's own tests and
 * mirrored by `src/test/msw/identity.test.ts`; populated-data e2e is
 * deferred to Task 06.0.
 */
test.describe('identity explorer', () => {
  const url = appUrl;
  /** A well-formed surrogate id nobody has. */
  const ID = '0123456789abcdef0123456789abcdef';
  const COMMON_SORTS = [
    'last_seen_at',
    'first_seen_at',
    'redirect_count',
    'current_risk_score',
  ];
  const RISK_LEVELS = ['low', 'medium', 'high', 'critical'];

  interface Collection {
    /** Audit name of the record kind, and prefix of its commands. */
    kind: 'visitor' | 'fingerprint' | 'ip';
    /** Path of the list. */
    path: string;
    /** The three relation sub-paths the kind declares. */
    relations: readonly string[];
    /** `sort_by` allowlist. */
    sorts: readonly string[];
    /** Whether the list declares the `provider` filter. */
    provider: boolean;
    /** Message of the `404` of the object route. */
    notFound: string;
  }

  const COLLECTIONS: readonly Collection[] = [
    {
      kind: 'visitor',
      path: `${API}/visitor-profiles`,
      relations: ['events', 'fingerprints', 'ips'],
      sorts: COMMON_SORTS,
      provider: false,
      notFound: 'visitor not found',
    },
    {
      kind: 'fingerprint',
      path: `${API}/fingerprints`,
      relations: ['events', 'ips', 'regenerations'],
      sorts: [...COMMON_SORTS, 'confidence'],
      provider: true,
      notFound: 'fingerprint not found',
    },
    {
      kind: 'ip',
      path: `${API}/ips`,
      relations: ['events', 'fingerprints', 'visitors'],
      sorts: COMMON_SORTS,
      provider: false,
      notFound: 'ip not found',
    },
  ];
  const ALL_RELATIONS = [
    'events',
    'fingerprints',
    'ips',
    'visitors',
    'regenerations',
  ];

  /** The five routes of a collection, for one id. */
  function routesOf(collection: Collection, id = ID): string[] {
    return [
      collection.path,
      `${collection.path}/${id}`,
      ...collection.relations.map(
        (relation) => `${collection.path}/${id}/${relation}`,
      ),
    ];
  }
  const ALL_ROUTES = COLLECTIONS.flatMap((collection) => routesOf(collection));

  /** A random, well-formed surrogate id: a target nobody else reads. */
  function randomId(): string {
    return randomBytes(16).toString('hex');
  }

  let newContext: () => Promise<APIRequestContext>;
  const sessions: Session[] = [];
  /** One Admin session for the read-only checks of this block. */
  let admin: Session;

  test.beforeAll(async ({ playwright }) => {
    if (SKIP_SUITE()) {
      return;
    }
    newContext = () => playwright.request.newContext();
    admin = await signInAdminApi(newContext, url);
  });

  test.afterAll(async () => {
    await admin.api.dispose();
  });

  test.afterEach(async () => {
    await Promise.all(sessions.splice(0).map((session) => session.api.dispose()));
  });

  async function sessionOf(
    user: Pick<TestUser, 'username' | 'passphrase'>,
    target = url,
  ): Promise<Session> {
    const session = await signInApiAs(
      newContext,
      target,
      user.username,
      user.passphrase,
    );
    sessions.push(session);
    return session;
  }

  /** `200` with a JSON body, never cached, holding no digest. */
  async function served<T>(session: Session, path: string): Promise<T> {
    const response = await session.api.get(url(path));
    expect(response.status(), `GET ${path}`).toBe(200);
    expect(response.headers()['content-type']).toContain('application/json');
    expect(response.headers()['cache-control']).toBe('no-store');
    const body = (await response.json()) as T;
    expect(leaksOf(body, []), `GET ${path}`).toEqual([]);
    return body;
  }

  async function refused(
    session: Session,
    path: string,
    status: number,
    code: string,
  ): Promise<string> {
    const response = await session.api.get(url(path));
    expect(response.status(), `GET ${path}`).toBe(status);
    const { message } = await expectError(response, status, code);
    return message;
  }

  const invalid = (session: Session, path: string): Promise<string> =>
    refused(session, path, 400, 'invalid_request');

  interface AuditItem {
    occurred_at: number;
    console_user: string;
    transport: string;
    action: string;
    target_type?: string;
    target_id?: string;
    result: string;
    request_id?: string;
    fields: string[];
    source_present: boolean;
  }

  /** The audit rows of one user, oldest first. */
  async function auditOf(username: string): Promise<AuditItem[]> {
    const body = await served<{ items: AuditItem[]; total: number }>(
      admin,
      `${AUDIT}?user=${username}&page_size=500`,
    );
    expect(body.items).toHaveLength(body.total);
    return [...body.items].reverse();
  }

  test('anonymous: 401 not_authenticated on all fifteen routes, whatever the id', async ({
    request,
  }) => {
    expect(ALL_ROUTES).toHaveLength(15);
    for (const path of [
      ...ALL_ROUTES,
      `${API}/visitor-profiles/not-an-id`,
      `${API}/ips/not-an-id/events`,
    ]) {
      await expectError(
        await request.get(url(path)),
        401,
        'not_authenticated',
      );
    }
  });

  test('every list is the empty envelope, exactly: nothing collects identity data yet', async () => {
    for (const collection of COLLECTIONS) {
      const lists = [
        collection.path,
        ...collection.relations.map(
          (relation) => `${collection.path}/${ID}/${relation}`,
        ),
      ];
      for (const path of lists) {
        const body = await served<Record<string, unknown>>(admin, path);
        // Four members in this order, and no `tracking` flag beside them.
        expect(Object.keys(body), path).toEqual([
          'items',
          'total',
          'page',
          'page_size',
        ]);
        expect(body, path).toEqual({
          items: [],
          total: 0,
          page: 1,
          page_size: 50,
        });
        // Paging is echoed; the size is capped at 500.
        expect(
          await served(admin, `${path}?page=3&page_size=7`),
          path,
        ).toEqual({ items: [], total: 0, page: 3, page_size: 7 });
        expect(await served(admin, `${path}?page_size=1000`), path).toEqual({
          items: [],
          total: 0,
          page: 1,
          page_size: 500,
        });
      }
    }
    // The dashboard agrees: tracking is not available.
    const overview = await served<{ tracking: { available: boolean } }>(
      admin,
      `${API}/analytics/overview`,
    );
    expect(overview.tracking).toEqual({ available: false });
  });

  test('a list takes its own sort fields and enumerated filters, and nothing else', async () => {
    for (const collection of COLLECTIONS) {
      const { path } = collection;
      for (const sort of collection.sorts) {
        for (const direction of ['asc', 'desc']) {
          await served(
            admin,
            `${path}?sort_by=${sort}&sort_direction=${direction}`,
          );
        }
      }
      for (const level of RISK_LEVELS) {
        await served(admin, `${path}?risk_level=${level}`);
      }
      await served(
        admin,
        `${path}?page=2&page_size=10&sort_by=last_seen_at&sort_direction=asc&risk_level=high`,
      );

      // Sorting: a pair or nothing, from the allowlist.
      const together = 'sort_by and sort_direction must be supplied together';
      expect(await invalid(admin, `${path}?sort_by=last_seen_at`)).toBe(together);
      expect(await invalid(admin, `${path}?sort_direction=asc`)).toBe(together);
      for (const sort of [
        'id',
        'ip_coarse',
        'provider',
        'current_risk_level',
        ...(collection.provider ? [] : ['confidence']),
      ]) {
        expect(
          await invalid(admin, `${path}?sort_by=${sort}&sort_direction=asc`),
          `${path} sort_by=${sort}`,
        ).toBe('invalid sort_by');
      }
      expect(
        await invalid(admin, `${path}?sort_by=last_seen_at&sort_direction=up`),
      ).toBe('sort_direction must be asc or desc');

      // The risk level is an enumeration, matched exactly.
      // (The empty value is outside it as well.)
      for (const level of ['LOW', 'severe', 'lo', '']) {
        expect(
          await invalid(admin, `${path}?risk_level=${level}`),
          `${path} risk_level=${level}`,
        ).toBe('risk_level: not_in_enum');
      }

      // Paging.
      expect(await invalid(admin, `${path}?page=0`)).toBe(
        'page must be an integer >= 1',
      );
      for (const size of ['0', 'abc', '-1', '1.5']) {
        expect(await invalid(admin, `${path}?page_size=${size}`)).toBe(
          'page_size must be an integer >= 1',
        );
      }
      expect(await invalid(admin, `${path}?page=1&page=2`)).toBe(
        'duplicate query parameter: page',
      );

      // No free text, no hash filter, no time range, no filter by a
      // related record: none of these is a parameter of an identity list.
      for (const name of [
        'q',
        'search',
        'ip',
        'ip_coarse',
        'ip_hash',
        'fingerprint_hash',
        'visitor_hash',
        'visitor_id_hash',
        'client_id_hash',
        'from',
        'to',
        'bucket',
        'id',
        ...(collection.provider ? [] : ['provider']),
      ]) {
        expect(
          await invalid(admin, `${path}?${name}=${'a'.repeat(64)}`),
          `${path}?${name}`,
        ).toBe(`unknown query parameter: ${name}`);
      }
      for (const name of ['visitor_profile_id', 'fingerprint_id', 'ip_id']) {
        await invalid(admin, `${path}?${name}=${ID}`);
      }
    }
    // `provider` belongs to the fingerprint list alone.
    for (const provider of ['noop', 'thumbmark', 'fingerprint_pro']) {
      expect(
        await served(admin, `${API}/fingerprints?provider=${provider}`),
      ).toEqual({ items: [], total: 0, page: 1, page_size: 50 });
    }
  });

  test('an object route: 404 with the kind\'s message for an id nobody has, and no parameter at all', async () => {
    for (const collection of COLLECTIONS) {
      const path = `${collection.path}/${ID}`;
      expect(await refused(admin, path, 404, 'not_found')).toBe(
        collection.notFound,
      );
      for (const name of ['page', 'page_size', 'expand', 'risk_level', 'q']) {
        expect(await invalid(admin, `${path}?${name}=1`)).toBe(
          `unknown query parameter: ${name}`,
        );
      }
    }
  });

  test('a related route: paging only; an id nobody has is an empty page; an undeclared relation is no route', async () => {
    for (const collection of COLLECTIONS) {
      for (const relation of collection.relations) {
        const path = `${collection.path}/${ID}/${relation}`;
        for (const name of ['risk_level', 'provider', 'q', 'from', 'slug']) {
          expect(await invalid(admin, `${path}?${name}=low`), path).toBe(
            `unknown query parameter: ${name}`,
          );
        }
        // No sort on a related list, in any spelling.
        await invalid(admin, `${path}?sort_by=occurred_at`);
        await invalid(admin, `${path}?sort_by=last_seen_at&sort_direction=desc`);
        expect(await invalid(admin, `${path}?page=0`)).toBe(
          'page must be an integer >= 1',
        );
      }
      // The relation is part of the route, not a variable.
      for (const relation of [
        ...ALL_RELATIONS.filter(
          (name) => !collection.relations.includes(name),
        ),
        'signals',
        'hash',
      ]) {
        expect(
          await refused(
            admin,
            `${collection.path}/${ID}/${relation}`,
            404,
            'not_found',
          ),
        ).toBe('Route not found');
      }
      for (const path of [
        `${collection.path}/`,
        `${collection.path}/${ID}/`,
        `${collection.path}/${ID}/events/extra`,
      ]) {
        expect(await refused(admin, path, 404, 'not_found')).toBe(
          'Route not found',
        );
      }
    }
  });

  test('{id}: 32 lowercase hex digits, decoded once, checked before the role and the record', async () => {
    const reader = await createUser(admin, url, 'ct-idgrammar');
    const theirs = await sessionOf(reader);
    const HOSTILE = [
      'x',
      ID.slice(0, 31),
      `${ID}0`,
      ID.toUpperCase(),
      'g'.repeat(32),
      // The shape of a stored digest: never an address of anything.
      'a'.repeat(64),
      '203.0.113.7',
      `${ID.slice(0, 31)}%20`,
      `${ID.slice(0, 31)}%2F`,
      // Encoded twice: after ONE decode it still holds a `%`.
      `%2530${ID.slice(1)}`,
    ];
    for (const collection of COLLECTIONS) {
      for (const id of HOSTILE) {
        for (const path of routesOf(collection, id).slice(1)) {
          // The same answer for both roles: the grammar comes first.
          expect(await invalid(admin, path), path).toBe('invalid id');
          expect(await invalid(theirs, path), path).toBe('invalid id');
        }
      }
      // Encoded once, the id is the id: a lookup, hence 404.
      expect(
        await refused(
          admin,
          `${collection.path}/%30${ID.slice(1)}`,
          404,
          'not_found',
        ),
      ).toBe(collection.notFound);
    }
    // A malformed address was never a read: nothing is on record for it.
    expect(
      (await auditOf(reader.username)).map((row) => row.action),
    ).toEqual(['login.success']);
  });

  test('only GET: 405 method_not_allowed with Allow', async () => {
    const headers = mutationHeaders(admin);
    for (const path of ALL_ROUTES) {
      for (const send of [
        () => admin.api.post(url(path), { headers, data: {} }),
        () => admin.api.put(url(path), { headers, data: {} }),
        () => admin.api.patch(url(path), { headers, data: {} }),
        () => admin.api.delete(url(path), { headers, data: {} }),
      ]) {
        const response = await send();
        await expectError(response, 405, 'method_not_allowed');
        expect(response.headers().allow).toBe('GET');
      }
    }
  });

  test('a read-only session: 403 not_authorized on all fifteen routes - after the parameters, before the record', async () => {
    const reader = await createUser(admin, url, 'ct-idreader');
    const theirs = await sessionOf(reader);
    for (const path of ALL_ROUTES) {
      expect(await refused(theirs, path, 403, 'not_authorized'), path).toBe(
        'permission denied',
      );
    }
    // With valid parameters as well - and the visitors of a link, which
    // is a visitor traversal too.
    for (const path of [
      `${API}/visitor-profiles?risk_level=high&page=2`,
      `${API}/fingerprints?provider=thumbmark&sort_by=confidence&sort_direction=desc`,
      `${API}/ips/${ID}/visitors?page_size=5`,
    ]) {
      await refused(theirs, path, 403, 'not_authorized');
    }
    // A request that is malformed is refused as malformed (the same
    // answer an admin gets), so the 403 tells nothing about a record:
    // an id nobody has is 403 like any other.
    expect(await invalid(theirs, `${API}/visitor-profiles?q=x`)).toBe(
      'unknown query parameter: q',
    );
    expect(await invalid(theirs, `${API}/ips/${ID}?page=1`)).toBe(
      'unknown query parameter: page',
    );
    // The role still reads what it may.
    await served(theirs, `${API}/analytics/overview`);

    // Every refused read is on record: one row per command, with the
    // surrogate id it addressed and nothing that was sent beside it.
    const rows = (await auditOf(reader.username)).filter(
      (row) => row.action !== 'login.success',
    );
    expect(
      rows.map((row) => {
        const bare: Partial<AuditItem> = { ...row };
        delete bare.occurred_at;
        delete bare.request_id;
        return bare;
      }),
    ).toEqual(
      COLLECTIONS.flatMap(({ kind }) =>
        ['list', 'get', 'related'].map((verb) => ({
          console_user: reader.username,
          transport: 'admin',
          action: `${kind}.${verb}`,
          target_type: kind,
          ...(verb === 'list' ? {} : { target_id: ID }),
          result: 'not_authorized',
          fields: [],
          source_present: true,
        })),
      ),
    );
    for (const row of rows) {
      expect(row.request_id).toMatch(/^[0-9a-f]{32}$/);
    }
    expect(leaksOf(rows, [reader.passphrase])).toEqual([]);
    const text = JSON.stringify(rows);
    for (const value of ['high', 'thumbmark', 'confidence']) {
      expect(text, `the audit rows repeat "${value}"`).not.toContain(value);
    }
  });

  test('served reads are on record: one bounded, values-free row per session and command', async () => {
    // An admin of this test's own, so that its rows can be told apart.
    const reviewer = await createUser(admin, url, 'ct-idadmin', 'admin');
    try {
      const theirs = await sessionOf(reviewer);
      const first = randomId();
      const second = randomId();
      const requestIds: Record<string, string> = {};
      const read = async (action: string, path: string): Promise<void> => {
        const response = await theirs.api.get(url(path));
        expect(response.status(), path).toBe(200);
        requestIds[action] ??= response.headers()['x-request-id'] ?? '';
      };
      // Filters, sorts and pages are sent - none of them may be recorded.
      await read(
        'visitor.list',
        `${API}/visitor-profiles?risk_level=critical&sort_by=redirect_count&sort_direction=asc`,
      );
      await read('visitor.list', `${API}/visitor-profiles?page=4&page_size=9`);
      await read('visitor.related', `${API}/visitor-profiles/${first}/events`);
      await read('visitor.related', `${API}/visitor-profiles/${second}/ips`);
      await read('fingerprint.list', `${API}/fingerprints?provider=fingerprint_pro`);
      await read(
        'fingerprint.related',
        `${API}/fingerprints/${first}/regenerations`,
      );
      await read('ip.list', `${API}/ips?risk_level=medium`);
      await read('ip.related', `${API}/ips/${second}/visitors`);
      // A record nobody has (404) and a malformed request (400) are not
      // reads of anything: no row.
      for (const collection of COLLECTIONS) {
        await refused(theirs, `${collection.path}/${first}`, 404, 'not_found');
        await invalid(theirs, `${collection.path}?q=critical`);
      }

      const rows = (await auditOf(reviewer.username)).filter(
        (row) => row.action !== 'login.success',
      );
      const expected = [
        ['visitor.list', 'visitor', undefined],
        // One row for the command, whatever it addressed afterwards.
        ['visitor.related', 'visitor', first],
        ['fingerprint.list', 'fingerprint', undefined],
        ['fingerprint.related', 'fingerprint', first],
        ['ip.list', 'ip', undefined],
        ['ip.related', 'ip', second],
      ] as const;
      expect(rows).toEqual(
        expected.map(([action, kind, target]) => ({
          occurred_at: expect.any(Number),
          console_user: reviewer.username,
          transport: 'admin',
          action,
          target_type: kind,
          ...(target === undefined ? {} : { target_id: target }),
          result: 'ok',
          request_id: requestIds[action],
          fields: [],
          source_present: true,
        })),
      );
      // Values-free: no filter value, no sort field, no digest, no
      // `source_ip_hash` - the source is stored, never returned.
      expect(leaksOf(rows, [reviewer.passphrase])).toEqual([]);
      const text = JSON.stringify(rows);
      for (const value of [
        'critical',
        'medium',
        'redirect_count',
        'fingerprint_pro',
        'source_ip',
      ]) {
        expect(text, `the audit rows repeat "${value}"`).not.toContain(value);
      }

      // Bounded per session: a second session of the same admin gets a
      // row of its own for the same command.
      const again = await sessionOf(reviewer);
      await served(again, `${API}/visitor-profiles`);
      await served(again, `${API}/visitor-profiles`);
      expect(
        (await auditOf(reviewer.username)).filter(
          (row) => row.action === 'visitor.list',
        ),
      ).toHaveLength(2);
    } finally {
      // The seeded admin stays the only active one.
      expect(
        (await postUserAction(admin, url, reviewer.username, 'disable')).status(),
      ).toBe(200);
    }
  });

  test('a spent identity budget is 429 rate_limited with Retry-After; malformed ids are free and other budgets untouched', async () => {
    // The fourth backend: a budget of a few identity reads per session.
    const target = identityBudgetUrl;
    const budget = identityRateLimit();
    const { username, passphrase } = backend();
    const session = await sessionOf({ username, passphrase }, target);
    const get = (path: string): Promise<APIResponse> =>
      session.api.get(target(path));

    // Refused for its address or its method: not counted.
    for (let attempt = 0; attempt < budget + 2; attempt += 1) {
      await expectError(
        await get(`${API}/visitor-profiles/not-an-id`),
        400,
        'invalid_request',
      );
      await expectError(
        await session.api.post(target(`${API}/ips`), {
          headers: mutationHeaders(session),
          data: {},
        }),
        405,
        'method_not_allowed',
      );
    }

    // Counted: every identity read that reached the budget - a served
    // list, a related list, a 404 and a refused parameter alike.
    const spend = [
      [`${API}/visitor-profiles`, 200],
      [`${API}/fingerprints/${ID}/events`, 200],
      [`${API}/ips/${ID}`, 404],
      [`${API}/ips?q=x`, 400],
    ] as const;
    for (let attempt = 0; attempt < budget; attempt += 1) {
      const [path, status] = spend[attempt % spend.length] ?? spend[0];
      expect((await get(path)).status(), `read #${String(attempt + 1)}`).toBe(
        status,
      );
    }
    for (const path of [
      `${API}/visitor-profiles`,
      `${API}/fingerprints`,
      `${API}/ips`,
      `${API}/ips/${ID}`,
      `${API}/visitor-profiles/${ID}/events`,
      // The budget is checked before the parameters.
      `${API}/fingerprints?q=x`,
    ]) {
      const limited = await get(path);
      expect(
        (await expectError(limited, 429, 'rate_limited')).message,
        path,
      ).toBe('too many requests');
      const wait = Number(limited.headers()['retry-after']);
      expect(Number.isInteger(wait)).toBe(true);
      expect(wait).toBeGreaterThan(0);
      expect(wait).toBeLessThanOrEqual(60);
    }
    // The grammar still comes first.
    await expectError(
      await get(`${API}/visitor-profiles/not-an-id`),
      400,
      'invalid_request',
    );

    // It is a budget of its own: the session's other reads go on...
    expect((await get(`${API}/console-users`)).status()).toBe(200);
    expect((await get(`${AUDIT}?page_size=1`)).status()).toBe(200);
    expect((await get(`${API}/analytics/overview`)).status()).toBe(200);
    // ...and another session of the same admin has its own.
    const other = await sessionOf({ username, passphrase }, target);
    expect(
      (await other.api.get(target(`${API}/visitor-profiles`))).status(),
    ).toBe(200);

    // A throttled read is not a read: the log of this backend holds one
    // `visitor.list` row per session above, and none for a 404 or a 429.
    const total = async (action: string): Promise<number> =>
      (
        (await (
          await other.api.get(target(`${AUDIT}?action=${action}&page_size=500`))
        ).json()) as { total: number }
      ).total;
    expect(await total('visitor.list')).toBe(2);
    expect(await total('fingerprint.related')).toBe(1);
    expect(await total('ip.get')).toBe(0);
    expect(await total('ip.list')).toBe(0);
  });
});
