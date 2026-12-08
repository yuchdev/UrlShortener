import { describe, expect, it } from 'vitest';

import { consoleUserSchema } from '../api/consoleUserSchemas';
import {
  consoleUserPath,
  isConsoleUser,
  isValidUsername,
  otherRole,
  PASSWORD_MAX_BYTES,
  PASSWORD_MIN_BYTES,
  passwordByteLength,
  passwordProblem,
  soleActiveAdmin,
  usernameProblem,
  type ConsoleUser,
} from './consoleUser';

function user(overrides: Partial<ConsoleUser>): ConsoleUser {
  return {
    username: 'someone',
    role: 'read-only',
    status: 'active',
    created_at: '2026-06-01T00:00:00Z',
    ...overrides,
  };
}

describe('username grammar', () => {
  it.each([
    'abc',
    '0ab',
    'a.b',
    'a_b-c.d',
    'a'.repeat(64),
    `9${'.'.repeat(63)}`,
  ])('accepts %s', (name) => {
    expect(isValidUsername(name)).toBe(true);
    expect(usernameProblem(name)).toBeNull();
  });

  it.each([
    ['too short', 'ab'],
    ['too long', 'a'.repeat(65)],
    ['upper case', 'Alice'],
    ['upper case inside', 'alIce'],
    ['leading dot', '.abc'],
    ['leading hyphen', '-abc'],
    ['leading underscore', '_abc'],
    ['a space', 'al ice'],
    ['surrounding blanks', ' alice '],
    ['a slash', 'al/ice'],
    ['a percent sign', 'al%69ce'],
    ['non-ASCII', 'alicé'],
    ['a line break', 'alice\n'],
  ])('refuses %s', (_, name) => {
    expect(isValidUsername(name)).toBe(false);
    const problem = usernameProblem(name);
    // The message says what IS allowed.
    expect(problem).toMatch(/lower-case letters \(a-z\), digits/);
    expect(problem).toMatch(/3 to 64 characters/);
  });

  it('asks for a username when the field is empty', () => {
    expect(usernameProblem('')).toBe('Enter a username.');
  });

  it.each(['enable', 'disable', 'reset-password'])(
    'refuses the reserved name %s',
    (name) => {
      expect(isValidUsername(name)).toBe(false);
      expect(usernameProblem(name)).toMatch(/reserved/);
    },
  );
});

describe('consoleUserPath', () => {
  it('builds the per-user paths', () => {
    expect(consoleUserPath('alice')).toBe('/console-users/alice');
    expect(consoleUserPath('a.b_c-d', 'disable')).toBe(
      '/console-users/a.b_c-d/disable',
    );
    expect(consoleUserPath('bob', 'enable')).toBe('/console-users/bob/enable');
    expect(consoleUserPath('bob', 'reset-password')).toBe(
      '/console-users/bob/reset-password',
    );
  });

  it.each(['', 'ab', 'Alice', '../x', 'a/b', 'a%2fb', 'disable', 'a b c'])(
    'throws for %j instead of producing a path',
    (name) => {
      expect(() => consoleUserPath(name)).toThrow(/not a valid username/);
      expect(() => consoleUserPath(name, 'disable')).toThrow();
    },
  );
});

describe('password length (UTF-8 bytes)', () => {
  it('counts bytes, not characters', () => {
    expect(passwordByteLength('abc')).toBe(3);
    expect(passwordByteLength('é')).toBe(2);
    expect(passwordByteLength('€')).toBe(3);
    expect(passwordByteLength('😀')).toBe(4);
    expect(passwordByteLength(' a ')).toBe(3);
  });

  it('accepts exactly the limits', () => {
    expect(passwordProblem('x'.repeat(PASSWORD_MIN_BYTES))).toBeNull();
    expect(passwordProblem('x'.repeat(PASSWORD_MAX_BYTES))).toBeNull();
  });

  it('refuses one byte under and one byte over', () => {
    expect(passwordProblem('x'.repeat(PASSWORD_MIN_BYTES - 1))).toBe(
      'Too short: 11 bytes, at least 12 are required.',
    );
    expect(passwordProblem('x'.repeat(PASSWORD_MAX_BYTES + 1))).toBe(
      'Too long: 1025 bytes, at most 1024 are allowed.',
    );
  });

  it('applies the limits to multi-byte text by its encoded length', () => {
    // 6 characters, 12 bytes: long enough.
    expect(passwordProblem('é'.repeat(6))).toBeNull();
    // 3 characters, 12 bytes.
    expect(passwordProblem('😀'.repeat(3))).toBeNull();
    // 11 characters but 22 bytes: fine; 5 characters, 10 bytes: too short.
    expect(passwordProblem('é'.repeat(11))).toBeNull();
    expect(passwordProblem('é'.repeat(5))).toMatch(/^Too short: 10 bytes/);
    // 512 characters = 1024 bytes is the last accepted; 513 is 1026 bytes.
    expect(passwordProblem('é'.repeat(512))).toBeNull();
    expect(passwordProblem('é'.repeat(513))).toMatch(/^Too long: 1026 bytes/);
    // 1024 CHARACTERS of 3 bytes each is far over.
    expect(passwordProblem('€'.repeat(1024))).toMatch(/^Too long: 3072 bytes/);
  });

  it('has no composition rule and never trims', () => {
    expect(passwordProblem('a'.repeat(12))).toBeNull();
    expect(passwordProblem(' '.repeat(12))).toBeNull();
    expect(passwordProblem(`  ${'x'.repeat(8)}  `)).toBeNull();
  });

  it('never repeats the value in a message', () => {
    const short = ['zq', 'vk', 'wx'].join('');
    expect(passwordProblem(short)).not.toContain(short);
    const long = short.repeat(200);
    expect(passwordProblem(long)).not.toContain(short);
    expect(passwordProblem('')).toBe('Enter a password.');
  });
});

describe('soleActiveAdmin', () => {
  const alice = user({ username: 'alice', role: 'admin' });
  const bob = user({ username: 'bob' });
  const carol = user({ username: 'carol', role: 'admin' });

  it('names the only active admin when the page holds every user', () => {
    expect(soleActiveAdmin([alice, bob], 2)).toBe('alice');
  });

  it('ignores disabled admins', () => {
    expect(
      soleActiveAdmin([alice, { ...carol, status: 'disabled' }, bob], 3),
    ).toBe('alice');
  });

  it('is undefined with two active admins', () => {
    expect(soleActiveAdmin([alice, bob, carol], 3)).toBeUndefined();
  });

  it('is undefined when users lie outside the page (unknowable)', () => {
    expect(soleActiveAdmin([alice, bob], 3)).toBeUndefined();
  });

  it('is undefined without any active admin on the page', () => {
    expect(soleActiveAdmin([bob], 1)).toBeUndefined();
  });
});

describe('user summary shape', () => {
  it('accepts the documented keys, with or without last_login_at', () => {
    expect(isConsoleUser(user({}))).toBe(true);
    expect(isConsoleUser(user({ last_login_at: 1_780_000_000 }))).toBe(true);
    expect(isConsoleUser(user({ last_login_at: null }))).toBe(true);
    expect(consoleUserSchema.safeParse(user({})).success).toBe(true);
  });

  it('refuses a body that is not a summary', () => {
    expect(isConsoleUser(null)).toBe(false);
    expect(isConsoleUser([])).toBe(false);
    expect(isConsoleUser({ username: 'alice' })).toBe(false);
    expect(isConsoleUser({ ...user({}), created_at: null })).toBe(false);
  });

  it('the strict schema refuses a hash or an id beside the summary', () => {
    expect(
      consoleUserSchema.safeParse({ ...user({}), id: 'usr_1' }).success,
    ).toBe(false);
    expect(
      consoleUserSchema.safeParse({ ...user({}), password_hash: 'x' }).success,
    ).toBe(false);
  });

  it('otherRole flips between the two roles', () => {
    expect(otherRole('admin')).toBe('read-only');
    expect(otherRole('read-only')).toBe('admin');
  });
});
