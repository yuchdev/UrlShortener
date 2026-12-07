import { describe, expect, it } from 'vitest';

import {
  LAST_ADMIN_MESSAGE,
  mockConsoleUsers,
} from '../test/msw/consoleUsers';
import {
  ADMIN_IDENTITY,
  MOCK_MUTATION_RETRY_AFTER_SECONDS,
  mockBackend,
  READ_ONLY_IDENTITY,
} from '../test/msw/mockBackend';
import { ApiError } from './apiClient';
import { fetchMe } from './authApi';
import {
  createConsoleUser,
  describeConsoleUserError,
  LAST_ADMIN_SERVER_MESSAGE,
  resetConsoleUserPassword,
  setConsoleUserEnabled,
  setConsoleUserRole,
  USERNAME_TAKEN_MESSAGE,
  withoutSecret,
} from './consoleUsersApi';
import { fetchPage } from './queryApi';

/** A synthetic password, assembled at runtime (no literal in the sources). */
const ENTRY = ['synthetic', 'console', 'entry', '01'].join('-');

/** Signs in and loads the CSRF token the way the app does. */
async function signIn(identity = ADMIN_IDENTITY): Promise<void> {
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

function lastMutation() {
  const last = mockConsoleUsers.mutations.at(-1);
  if (last === undefined) {
    throw new Error('no mutation was received');
  }
  return last;
}

describe('consoleUsersApi: requests', () => {
  it('creates with exactly {username, password, role}, CSRF and JSON', async () => {
    await signIn();
    const created = await createConsoleUser({
      username: 'erin',
      password: ENTRY,
      role: 'read-only',
    });
    expect(created).toMatchObject({
      username: 'erin',
      role: 'read-only',
      status: 'active',
    });
    expect(lastMutation()).toEqual({
      method: 'POST',
      path: '/console-users',
      body: { username: 'erin', password: ENTRY, role: 'read-only' },
      status: 200,
    });
    const [request] = mockBackend.requestsTo(
      'POST',
      '/admin/api/v1/console-users',
    );
    expect(request?.headers.get('Content-Type')).toBe('application/json');
    expect(request?.headers.get('X-CSRF-Token')).toBe(mockBackend.csrf);
    // The secret is in the body only: never in a path or a query string.
    expect(mockBackend.requests.map((entry) => entry.path).join(' ')).not.toContain(
      ENTRY,
    );
  });

  it('changes a role with PATCH {role}', async () => {
    await signIn();
    await expect(setConsoleUserRole('bob', 'admin')).resolves.toMatchObject({
      username: 'bob',
      role: 'admin',
    });
    expect(lastMutation()).toEqual({
      method: 'PATCH',
      path: '/console-users/bob',
      body: { role: 'admin' },
      status: 200,
    });
  });

  it('resets a password with POST {password}', async () => {
    await signIn();
    await resetConsoleUserPassword('bob', ENTRY);
    expect(lastMutation()).toEqual({
      method: 'POST',
      path: '/console-users/bob/reset-password',
      body: { password: ENTRY },
      status: 200,
    });
  });

  it('disables and enables with an empty JSON object', async () => {
    await signIn();
    await expect(setConsoleUserEnabled('bob', false)).resolves.toMatchObject({
      status: 'disabled',
    });
    expect(lastMutation()).toEqual({
      method: 'POST',
      path: '/console-users/bob/disable',
      body: {},
      status: 200,
    });
    await expect(setConsoleUserEnabled('bob', true)).resolves.toMatchObject({
      status: 'active',
    });
    expect(lastMutation()).toEqual({
      method: 'POST',
      path: '/console-users/bob/enable',
      body: {},
      status: 200,
    });
  });

  it.each(['Bob', 'a/b', '../admin', 'ab', 'disable', 'bob%2Fdisable', ''])(
    'never sends a request for the invalid username %j',
    async (name) => {
      await signIn();
      const before = mockBackend.requests.length;
      expect(() => setConsoleUserRole(name, 'admin')).toThrow(
        /not a valid username/,
      );
      expect(() => resetConsoleUserPassword(name, ENTRY)).toThrow();
      expect(() => setConsoleUserEnabled(name, false)).toThrow();
      expect(() => setConsoleUserEnabled(name, true)).toThrow();
      expect(mockBackend.requests).toHaveLength(before);
      expect(mockConsoleUsers.mutations).toHaveLength(0);
    },
  );
});

describe('consoleUsersApi: refusals', () => {
  it('reports the documented failures as ApiError', async () => {
    await signIn();
    const duplicate = await failure(
      createConsoleUser({ username: 'bob', password: ENTRY, role: 'admin' }),
    );
    expect([duplicate.status, duplicate.code]).toEqual([409, 'slug_conflict']);
    expect(duplicate.message).toBe('username already exists');
    // A disabled user's name cannot be reused either.
    const reused = await failure(
      createConsoleUser({ username: 'dave', password: ENTRY, role: 'admin' }),
    );
    expect([reused.status, reused.code]).toEqual([409, 'slug_conflict']);

    const missing = await failure(setConsoleUserRole('nobody', 'admin'));
    expect([missing.status, missing.code]).toEqual([404, 'not_found']);

    const short = await failure(resetConsoleUserPassword('bob', 'x'.repeat(11)));
    expect(short.code).toBe('invalid_request');
    // The field's name and nothing else, as the real listener words it.
    expect(short.message).toBe('password');

    mockBackend.rateLimitMutations(1);
    const limited = await failure(setConsoleUserEnabled('bob', false));
    expect(limited.code).toBe('rate_limited');
    expect(limited.retryAfterSeconds).toBe(MOCK_MUTATION_RETRY_AFTER_SECONDS);
    expect(mockConsoleUsers.find('bob')?.status).toBe('active');
  });

  it('refuses to disable or demote the last active admin', async () => {
    mockConsoleUsers.seed(
      mockConsoleUsers.users.filter((user) => user.username !== 'carol'),
    );
    await signIn();
    const disable = await failure(setConsoleUserEnabled('alice', false));
    expect(disable.code).toBe('invalid_request');
    expect(disable.message).toBe(LAST_ADMIN_MESSAGE);
    const demote = await failure(setConsoleUserRole('alice', 'read-only'));
    expect(demote.message).toBe(LAST_ADMIN_MESSAGE);
    expect(mockConsoleUsers.find('alice')).toMatchObject({
      role: 'admin',
      status: 'active',
    });
  });

  it('is refused for a read-only session, list included', async () => {
    await signIn(READ_ONLY_IDENTITY);
    const list = await failure(fetchPage('/console-users', {}));
    expect([list.status, list.code]).toEqual([403, 'not_authorized']);
    const change = await failure(setConsoleUserEnabled('alice', false));
    expect([change.status, change.code]).toEqual([403, 'not_authorized']);
  });

  it('a self password reset ends the session: the next request is 401', async () => {
    await signIn();
    await resetConsoleUserPassword('alice', ENTRY);
    const next = await failure(fetchPage('/console-users', {}));
    expect(next.status).toBe(401);
  });
});

describe('describeConsoleUserError', () => {
  it('shows the server wording of an invalid_request', () => {
    const described = describeConsoleUserError(
      'disable',
      new ApiError(400, 'invalid_request', LAST_ADMIN_MESSAGE, 'req_1'),
    );
    expect(described).toMatchObject({
      title: 'Invalid request',
      message: LAST_ADMIN_MESSAGE,
      retryable: false,
      requestId: 'req_1',
    });
  });

  it.each(['slug_conflict', 'conflict', 'already_exists'])(
    'explains a 409 %s on create as a taken username, not a deleted link',
    (code) => {
      const described = describeConsoleUserError(
        'create',
        new ApiError(409, code, 'server text'),
      );
      expect(described.title).toBe('Username not available');
      expect(described.message).toMatch(/cannot be reused/);
      expect(described.message).not.toMatch(/link/i);
      expect(described.retryable).toBe(false);
    },
  );

  it('explains the real 409 slug_conflict on create even without its status', () => {
    const described = describeConsoleUserError(
      'create',
      new ApiError(0, 'slug_conflict', 'username already exists', 'req_9'),
    );
    expect(described).toEqual({
      title: 'Username not available',
      message: USERNAME_TAKEN_MESSAGE,
      retryable: false,
      requestId: 'req_9',
    });
    expect(USERNAME_TAKEN_MESSAGE).toMatch(/disabled user/);
  });

  it.each([
    ['username', 'Username not accepted', /lower-case letters/],
    ['username: too_long', 'Username not accepted', /3 to 64 characters/],
    ['invalid username', 'Username not accepted', /lower-case letters/],
    ['password', 'Password not accepted', /12 to 1024 bytes/],
    ['password: too_long', 'Password not accepted', /12 to 1024 bytes/],
    ['role: not_in_enum', 'Role not accepted', /Admin or Read-only/],
  ])(
    'restates the rule of the field the server names (%j)',
    (serverMessage, title, rule) => {
      for (const code of ['invalid_request', 'invalid_field']) {
        const described = describeConsoleUserError(
          'create',
          new ApiError(400, code, serverMessage, 'req_2'),
        );
        expect(described.title).toBe(title);
        expect(described.message).toMatch(rule);
        expect(described.retryable).toBe(false);
        expect(described.requestId).toBe('req_2');
      }
    },
  );

  it('leaves a refusal that names no console-user field to the common text', () => {
    for (const serverMessage of [
      'is_admin: unknown',
      'request body must be a JSON object',
      'usernames are fine',
      LAST_ADMIN_SERVER_MESSAGE,
    ]) {
      expect(
        describeConsoleUserError(
          'set_role',
          new ApiError(400, 'invalid_request', serverMessage),
        ),
      ).toMatchObject({ title: 'Invalid request', message: serverMessage });
    }
    // The mock words the last-admin refusal as the listener does.
    expect(LAST_ADMIN_MESSAGE).toBe(LAST_ADMIN_SERVER_MESSAGE);
  });

  it('explains an unknown user', () => {
    expect(
      describeConsoleUserError(
        'reset_password',
        new ApiError(404, 'not_found', 'user not found'),
      ).title,
    ).toBe('User not found');
  });

  it('keeps the common explanations for everything else', () => {
    const limited = describeConsoleUserError(
      'create',
      new ApiError(429, 'rate_limited', 'too many requests', undefined, 17),
    );
    expect(limited.message).toBe(
      'This session sent too many requests. Try again in 17 s.',
    );
    expect(
      describeConsoleUserError(
        'enable',
        new ApiError(0, 'network_error', 'The server could not be reached'),
      ).title,
    ).toBe('Server unreachable');
  });
});

describe('withoutSecret', () => {
  it('replaces a message that repeats the password', () => {
    const error = new ApiError(400, 'invalid_request', `bad value ${ENTRY}`, 'r');
    const safe = withoutSecret(error, ENTRY);
    expect(safe.message).not.toContain(ENTRY);
    expect([safe.status, safe.code, safe.requestId]).toEqual([
      400,
      'invalid_request',
      'r',
    ]);
  });

  it('leaves every other failure as it is', () => {
    const error = new ApiError(400, 'invalid_request', 'password is too short');
    expect(withoutSecret(error, ENTRY)).toBe(error);
    expect(withoutSecret(error, '')).toBe(error);
  });
});
