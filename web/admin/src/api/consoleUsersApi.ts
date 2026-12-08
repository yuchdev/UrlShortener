import {
  consoleUserPath,
  CONSOLE_USERS_PATH,
  isConsoleUser,
  PASSWORD_MAX_BYTES,
  PASSWORD_MIN_BYTES,
  USERNAME_RULES,
  type ConsoleUser,
  type ConsoleUserRole,
} from '../model/consoleUser';
import { ApiError, apiClient } from './apiClient';
import {
  describeApiError,
  toApiError,
  type ApiErrorDescription,
  type SchemaLoader,
} from './queryApi';
import type { QueryScope } from './queryKeys';

/**
 * Console-user management (ADR 0004 §7, amended 2026-12-03; one command
 * per route):
 *
 *  - `GET   /console-users`                           -> `user.list`
 *  - `POST  /console-users` `{username,password,role}` -> `user.create`
 *  - `PATCH /console-users/{username}` `{role}`        -> `user.set_role`
 *  - `POST  /console-users/{username}/reset-password` `{password}`
 *  - `POST  /console-users/{username}/disable` `{}`    -> `user.disable`
 *  - `POST  /console-users/{username}/enable` `{}`     -> `user.enable`
 *
 * Reconciled with the real listener (Task 07.0/05): every route answers
 * `200` with the user summary; a role change, a disable and a password
 * reset revoke **every** session of the target user. Setting the role a
 * user already has is accepted and revokes nothing.
 *
 * `apiClient` adds the JSON content type and the CSRF header. Each body is
 * exactly the declared members: the server refuses anything else. A
 * mutation resolves only once the server has answered; nothing here
 * predicts the outcome.
 *
 * A password passed to {@link createConsoleUser} or
 * {@link resetConsoleUserPassword} goes into the request body and nowhere
 * else: these functions keep no reference to it, and callers must not
 * route it through React Query (whose mutation cache retains variables).
 */

/** Key scope of every console-user query. */
export const CONSOLE_USERS_SCOPE = ['consoleUsers'] as const satisfies QueryScope;

/** Development/test only: dropped from a release bundle. */
export const consoleUserItemSchema: SchemaLoader<ConsoleUser> | undefined =
  import.meta.env.DEV
    ? () =>
        import('./consoleUserSchemas').then(
          (module) => module.consoleUserSchema,
        )
    : undefined;

/** A user summary when the answer is one, else `undefined`. */
type Confirmed = ConsoleUser | undefined;

async function send(request: () => Promise<unknown>): Promise<Confirmed> {
  try {
    const answer = await request();
    return isConsoleUser(answer) ? answer : undefined;
  } catch (error) {
    throw toApiError(error);
  }
}

/** Body of `user.create`. */
export interface NewConsoleUser {
  /** The login name; must satisfy `isValidUsername`. */
  username: string;
  /** 12-1024 UTF-8 bytes, sent exactly as typed. */
  password: string;
  /** `admin` or `read-only`. */
  role: ConsoleUserRole;
}

/**
 * Creates a console user.
 *
 * @param user Username, password and role.
 * @returns The new user's summary, when the server returned one.
 * @throws ApiError `invalid_request` (400: a refused field),
 *   `slug_conflict` (409: the username exists or existed),
 *   `not_authorized` (403), `rate_limited` (429, with
 *   `retryAfterSeconds`), `network_error`, ...
 */
export function createConsoleUser(user: NewConsoleUser): Promise<Confirmed> {
  return send(() =>
    apiClient.post<unknown>(CONSOLE_USERS_PATH, {
      username: user.username,
      password: user.password,
      role: user.role,
    }),
  );
}

/**
 * Changes a user's role.
 *
 * @param username The user.
 * @param role The new role.
 * @returns The confirmed summary, when the server returned one.
 * @throws Error (not an `ApiError`, no request) for an invalid username.
 * @throws ApiError `invalid_request` (400, e.g. the last active admin),
 *   `not_authorized` (403), `not_found` (404), `rate_limited` (429), ...
 */
export function setConsoleUserRole(
  username: string,
  role: ConsoleUserRole,
): Promise<Confirmed> {
  const path = consoleUserPath(username);
  return send(() => apiClient.patch<unknown>(path, { role }));
}

/**
 * Replaces a user's password. The server revokes **every** session of that
 * user, the caller's own included when it is a self-reset.
 *
 * @param username The user.
 * @param password The new password, 12-1024 UTF-8 bytes, as typed.
 * @returns The confirmed summary, when the server returned one.
 * @throws Error (no request) for an invalid username.
 * @throws ApiError as {@link setConsoleUserRole}.
 */
export function resetConsoleUserPassword(
  username: string,
  password: string,
): Promise<Confirmed> {
  const path = consoleUserPath(username, 'reset-password');
  return send(() => apiClient.post<unknown>(path, { password }));
}

/**
 * Disables or re-enables a user. The body is an empty JSON object: the
 * commands take no argument besides the path's username.
 *
 * @param username The user.
 * @param enabled `false` to disable (revokes the user's sessions), `true`
 *   to enable (never restores a session).
 * @returns The confirmed summary, when the server returned one.
 * @throws Error (no request) for an invalid username.
 * @throws ApiError as {@link setConsoleUserRole}.
 */
export function setConsoleUserEnabled(
  username: string,
  enabled: boolean,
): Promise<Confirmed> {
  const path = consoleUserPath(username, enabled ? 'enable' : 'disable');
  return send(() => apiClient.post<unknown>(path, {}));
}

/** The console-user operations an error can come from. */
export type ConsoleUserOperation =
  | 'create'
  | 'set_role'
  | 'reset_password'
  | 'disable'
  | 'enable';

/**
 * Message of the server's refusal to disable or demote the only active
 * admin (`400 invalid_request`), as the real listener words it.
 */
export const LAST_ADMIN_SERVER_MESSAGE =
  'cannot disable or demote the last active admin';

/** Shown when `user.create` is refused because the name is taken. */
export const USERNAME_TAKEN_MESSAGE =
  'A user with this name exists or existed before. Usernames cannot be ' +
  'reused, not even that of a disabled user; choose another.';

/**
 * What the console says about a field the server refused. The server
 * names the field and nothing else (`username`, `password`, `password:
 * too_long`, `role: not_in_enum`, `invalid username` for the path): the
 * rule is restated here, and the value is never repeated.
 */
const REFUSED_FIELDS: Readonly<
  Record<string, { title: string; message: string }>
> = {
  username: {
    title: 'Username not accepted',
    message: `The server did not accept this username. Use ${USERNAME_RULES}`,
  },
  password: {
    title: 'Password not accepted',
    message:
      'The server did not accept this password. It must be ' +
      `${String(PASSWORD_MIN_BYTES)} to ${String(PASSWORD_MAX_BYTES)} bytes long.`,
  },
  role: {
    title: 'Role not accepted',
    message: 'The server did not accept this role. It must be Admin or Read-only.',
  },
};

/** The field a value-free refusal message names, if it is one of ours. */
function refusedField(message: string): string | undefined {
  if (message === 'invalid username') {
    return 'username';
  }
  const name = message.split(':')[0]?.trim() ?? '';
  return Object.hasOwn(REFUSED_FIELDS, name) ? name : undefined;
}

/**
 * Explains a refused console-user request. **The one place** that gives
 * the routes' answers a meaning of their own; everything else is
 * `describeApiError`.
 *
 * As observed on the real listener:
 *  - a username that exists - or existed: a disabled user's name is not
 *    reusable, and the comparison is case-insensitive - is `409
 *    slug_conflict` ("username already exists") on create. It gets the
 *    fixed text {@link USERNAME_TAKEN_MESSAGE}, not the URL-pair wording
 *    `describeApiError` has for that code; any other `409` on create is
 *    read the same way;
 *  - a refused field is `400 invalid_request` whose whole message is the
 *    field's name, optionally with the broken rule (`password`, `role:
 *    not_in_enum`); the rule is restated in the console's words
 *    (`invalid_field`, the command layer's name of the same refusal, is
 *    treated alike);
 *  - the last-admin refusal is `400 invalid_request` with
 *    {@link LAST_ADMIN_SERVER_MESSAGE}, shown as the server worded it;
 *  - an unknown user is `404 not_found`.
 *
 * @param operation What was attempted.
 * @param error The failure.
 * @returns What to show; never contains request data.
 */
export function describeConsoleUserError(
  operation: ConsoleUserOperation,
  error: ApiError,
): ApiErrorDescription {
  if (error.status === 409 || error.code === 'slug_conflict') {
    return {
      requestId: error.requestId,
      title: operation === 'create' ? 'Username not available' : 'Conflict',
      message:
        operation === 'create'
          ? USERNAME_TAKEN_MESSAGE
          : 'The user changed in the meantime. Review the list and try again.',
      retryable: false,
    };
  }
  if (error.code === 'not_found' && operation !== 'create') {
    return {
      requestId: error.requestId,
      title: 'User not found',
      message: 'This console user does not exist (any more).',
      retryable: false,
    };
  }
  if (error.code === 'invalid_request' || error.code === 'invalid_field') {
    const field = refusedField(error.message);
    const refused = field === undefined ? undefined : REFUSED_FIELDS[field];
    if (refused !== undefined) {
      return { requestId: error.requestId, ...refused, retryable: false };
    }
  }
  return describeApiError(error);
}

/**
 * Makes sure a failure cannot show a secret: should the server's message
 * contain the submitted password (it must not, T-188), the message is
 * replaced.
 *
 * @param error The failure of a request that carried `secret`.
 * @param secret The password that was sent.
 * @returns `error`, or a copy with a fixed message when it held `secret`.
 */
export function withoutSecret(error: ApiError, secret: string): ApiError {
  if (secret === '' || !error.message.includes(secret)) {
    return error;
  }
  return new ApiError(
    error.status,
    error.code,
    'The server refused the request.',
    error.requestId,
    error.retryAfterSeconds,
  );
}
