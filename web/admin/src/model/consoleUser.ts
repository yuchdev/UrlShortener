import { ADMIN_ROLES, type AdminRole } from './auth';
import type { ServerTime } from './linkAnalytics';
import type { PaginationConfig } from './pagination';

/**
 * Console users (`user.*`, ADR 0004 §6/§7 as amended 2026-12-03, and the
 * Task 07.0 backend spec 01).
 *
 * Reconciled with the real listener (Task 07.0/05; pinned by
 * `e2e/contract.spec.ts` and `e2e/console-users.spec.ts`): the summary's
 * key set, the two roles, the username grammar with its reserved names,
 * the 12-1024 byte password rule and the `sort_by` allowlist below are
 * what the server enforces. The server also accepts an upper-case
 * username and stores it lower-cased; the console asks for the lower-case
 * form instead, so that what is typed is what is created.
 */

/** The two roles a console user can have; there is no third. */
export const CONSOLE_USER_ROLES = ADMIN_ROLES;

/** A console-user role. */
export type ConsoleUserRole = AdminRole;

/** Role given to a new user unless the operator picks another: never admin. */
export const DEFAULT_NEW_USER_ROLE: ConsoleUserRole = 'read-only';

/** Values of a user summary's `status`. */
export const CONSOLE_USER_STATUSES = ['active', 'disabled'] as const;

/** A console-user status. */
export type ConsoleUserStatus = (typeof CONSOLE_USER_STATUSES)[number];

/**
 * A user summary, exactly as `user.*` returns it. It never carries a
 * password hash, an opaque id or any credential, and the console asks for
 * none.
 */
export interface ConsoleUser {
  /** Immutable, lower-case login name. */
  username: string;
  /** `admin` | `read-only`; an unknown value is shown verbatim. */
  role: string;
  /** `active` | `disabled`; an unknown value is shown verbatim. */
  status: string;
  /** Creation time (RFC 3339 string or UTC epoch seconds). */
  created_at: ServerTime;
  /** Latest sign-in; absent (or `null`) when the user never signed in. */
  last_login_at?: ServerTime | null;
}

/** Path of the collection, below `/admin/api/v1`. */
export const CONSOLE_USERS_PATH = '/console-users';

/**
 * The `sort_by` allowlist of `GET /console-users` (`username`,
 * `created_at`; anything else is `400 invalid_request`, and `sort_by`
 * must come with `sort_direction`). The list is requested **without**
 * a sort unless the operator sorts a column; the server's default order
 * is `created_at` ascending.
 */
export const CONSOLE_USER_SORT_FIELDS = ['username', 'created_at'] as const;

/** A sort field of the console-user list. */
export type ConsoleUserSortField = (typeof CONSOLE_USER_SORT_FIELDS)[number];

/** Pagination of the console-user list: server order unless sorted. */
export const CONSOLE_USER_PAGINATION = {
  sortFields: CONSOLE_USER_SORT_FIELDS,
} as const satisfies PaginationConfig<ConsoleUserSortField>;

/**
 * The one canonical username grammar (ADR 0004 §6): a lower-case ASCII
 * letter or digit, then 2-63 of `[a-z0-9._-]`; 3-64 bytes in total.
 */
export const USERNAME_PATTERN = /^[a-z0-9][a-z0-9._-]{2,63}$/;

/**
 * Names the server refuses because they are the suffixes of the per-user
 * routes.
 */
export const RESERVED_USERNAMES: readonly string[] = [
  'enable',
  'disable',
  'reset-password',
];

/** What a username may be, for display next to the field. */
export const USERNAME_RULES =
  '3 to 64 characters: lower-case letters (a-z), digits, ".", "_" or "-", ' +
  'starting with a letter or digit.';

/**
 * Tells whether a string is a username the server can address.
 *
 * @param value Any text, e.g. a path parameter or a list item.
 * @returns `true` when it matches {@link USERNAME_PATTERN} and is not
 *   reserved.
 */
export function isValidUsername(value: string): boolean {
  return USERNAME_PATTERN.test(value) && !RESERVED_USERNAMES.includes(value);
}

/**
 * Checks the username typed into the create form. The text is taken as
 * typed: it is neither trimmed nor lower-cased for the operator.
 *
 * @param text The field's text.
 * @returns `null` when acceptable, else what to show next to the field.
 */
export function usernameProblem(text: string): string | null {
  if (text === '') {
    return 'Enter a username.';
  }
  if (!USERNAME_PATTERN.test(text)) {
    return `Not a valid username. Use ${USERNAME_RULES}`;
  }
  if (RESERVED_USERNAMES.includes(text)) {
    return `"${text}" is reserved and cannot be a username.`;
  }
  return null;
}

/** Shortest password the server accepts, in UTF-8 bytes. */
export const PASSWORD_MIN_BYTES = 12;
/** Longest password the server accepts, in UTF-8 bytes. */
export const PASSWORD_MAX_BYTES = 1024;

const UTF8 = new TextEncoder();

/**
 * Length of a password as the server counts it.
 *
 * @param value The password, exactly as typed (never trimmed).
 * @returns Its length in UTF-8 bytes.
 */
export function passwordByteLength(value: string): number {
  return UTF8.encode(value).length;
}

/**
 * Checks a password against the only rule there is: its byte length.
 *
 * @param value The password, exactly as typed.
 * @returns `null` when acceptable, else a message that states lengths
 *   only - it never repeats any part of the value.
 */
export function passwordProblem(value: string): string | null {
  const bytes = passwordByteLength(value);
  if (bytes === 0) {
    return 'Enter a password.';
  }
  if (bytes < PASSWORD_MIN_BYTES) {
    return (
      `Too short: ${String(bytes)} bytes, at least ` +
      `${String(PASSWORD_MIN_BYTES)} are required.`
    );
  }
  if (bytes > PASSWORD_MAX_BYTES) {
    return (
      `Too long: ${String(bytes)} bytes, at most ` +
      `${String(PASSWORD_MAX_BYTES)} are allowed.`
    );
  }
  return null;
}

/** Sub-resource of one user that takes a `POST`. */
export type ConsoleUserAction = 'reset-password' | 'disable' | 'enable';

/**
 * Builds the API path of one user.
 *
 * @param username The user; must satisfy {@link isValidUsername}.
 * @param action Optional action sub-path.
 * @returns E.g. `/console-users/alice` or `/console-users/alice/disable`.
 * @throws Error when `username` is not a valid username: such a value
 *   never becomes a request.
 */
export function consoleUserPath(
  username: string,
  action?: ConsoleUserAction,
): string {
  if (!isValidUsername(username)) {
    throw new Error('consoleUserPath: not a valid username');
  }
  const base = `${CONSOLE_USERS_PATH}/${encodeURIComponent(username)}`;
  return action === undefined ? base : `${base}/${action}`;
}

function isServerTime(value: unknown): value is ServerTime {
  return typeof value === 'string' || typeof value === 'number';
}

/**
 * Structural check of a user summary, run in every build.
 *
 * @param body Any parsed JSON value.
 * @returns `true` when the documented keys are present with their types.
 */
export function isConsoleUser(body: unknown): body is ConsoleUser {
  if (typeof body !== 'object' || body === null || Array.isArray(body)) {
    return false;
  }
  const user = body as Record<string, unknown>;
  return (
    typeof user.username === 'string' &&
    typeof user.role === 'string' &&
    typeof user.status === 'string' &&
    isServerTime(user.created_at) &&
    (user.last_login_at === undefined ||
      user.last_login_at === null ||
      isServerTime(user.last_login_at))
  );
}

/** The role a role change would give a user: the other one of the two. */
export function otherRole(role: string): ConsoleUserRole {
  return role === 'admin' ? 'read-only' : 'admin';
}

/**
 * Finds the only active admin, where the list makes that knowable.
 *
 * The server alone enforces the last-admin rule; this merely lets the
 * console disable the "Disable" and demote controls it already knows
 * would be refused.
 *
 * @param items The users on screen.
 * @param total The server's count of all users.
 * @returns The username of the sole active admin when `items` holds every
 *   user (`items.length === total`) and exactly one of them is an active
 *   admin; `undefined` when there are several, or when users lie outside
 *   this page and the answer is therefore unknown.
 */
export function soleActiveAdmin(
  items: readonly ConsoleUser[],
  total: number,
): string | undefined {
  if (items.length !== total) {
    return undefined;
  }
  const admins = items.filter(
    (user) => user.role === 'admin' && user.status === 'active',
  );
  return admins.length === 1 ? admins[0]?.username : undefined;
}
