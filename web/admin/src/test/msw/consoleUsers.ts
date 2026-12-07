import { HttpResponse } from 'msw';

import type { ConsoleUser } from '../../model/consoleUser';
import type { PageResponse } from '../../model/pagination';
import {
  apiErrorResponse,
  mockBackend,
  rejectIfMutationRateLimited,
  rejectIfRateLimited,
  rejectUnlessAuthorized,
} from './mockBackend';

/**
 * Mock of the console-user routes, reconciled with the real listener
 * (Task 07.0/05; the statuses, codes and messages below are the ones
 * `e2e/contract.spec.ts` and `e2e/console-users.spec.ts` pin on the
 * binary). What it models:
 *
 *  - every route sits behind the session check, then - for mutations - the
 *    JSON content type and the CSRF token, then the Admin check
 *    (`403 not_authorized`, "permission denied"), then the per-session
 *    budget (`429 rate_limited` + `Retry-After`; the read budget for the
 *    list, the mutation budget for everything else);
 *  - `GET /console-users`: the strict list parser - only `page`,
 *    `page_size`, `sort_by` (`username`|`created_at`) and
 *    `sort_direction`, the two sort members together; anything else, a
 *    repeat or an empty segment is `400 invalid_request`. Envelope
 *    `{items,total,page,page_size}`; default order: `created_at`
 *    ascending;
 *  - bodies are closed sets: `{username,password,role}`, `{role}`,
 *    `{password}`, `{}`; a missing or undeclared member is
 *    `400 invalid_request` ("role: missing", "is_admin: unknown"), a body
 *    that is not an object "request body must be a JSON object";
 *  - username grammar `^[a-z0-9][a-z0-9._-]{2,63}$`, reserved `enable`,
 *    `disable`, `reset-password`; password 12-1024 UTF-8 bytes; role
 *    `admin`|`read-only`. A violation is `400 invalid_request` whose
 *    message is the field's name and nothing else ("username",
 *    "password", "role: not_in_enum"; "invalid username" for the path
 *    segment) - never the value. (The real server also lower-cases an
 *    upper-case username on create; the console never sends one, and the
 *    mock refuses it.)
 *  - a username that exists (a disabled one included: no reuse) is
 *    `409 slug_conflict` "username already exists"
 *    (`mockConsoleUsers.answerDuplicateWith` changes that, for the
 *    client's tolerance of another conflict code);
 *  - an unknown `{username}` is `404 not_found` "user not found";
 *  - disabling or demoting the last active admin is `400 invalid_request`
 *    with {@link LAST_ADMIN_MESSAGE};
 *  - `disable`, `reset-password` and a role change revoke the target's
 *    sessions: when the target is the signed-in user, the mock session
 *    ends and the next request is `401`. Setting the role a user already
 *    has changes nothing and revokes nothing (Task 07.0/05 backend fix).
 *    `enable` restores nothing;
 *  - a success answers `200` with the user summary `{username, role,
 *    status, created_at, last_login_at?}` - never a hash or an id.
 */

const BASE_SECONDS = Date.UTC(2026, 5, 1) / 1000;

function isoSeconds(seconds: number): string {
  return new Date(seconds * 1000).toISOString().replace('.000Z', 'Z');
}

/**
 * Builds one user-summary fixture.
 *
 * @param index Position in the data set; drives the timestamps.
 * @param overrides Fields to replace.
 * @returns The fixture; `last_login_at` is absent unless overridden.
 */
export function makeConsoleUser(
  index: number,
  overrides: Partial<ConsoleUser> = {},
): ConsoleUser {
  return {
    username: `user-${String(index).padStart(3, '0')}`,
    role: 'read-only',
    status: 'active',
    created_at: isoSeconds(BASE_SECONDS + index * 3600),
    ...overrides,
  };
}

/**
 * The default data set: the two mock accounts (`alice`, admin; `bob`,
 * read-only), a second admin and a disabled user.
 */
function defaultUsers(): ConsoleUser[] {
  return [
    makeConsoleUser(1, {
      username: 'alice',
      role: 'admin',
      last_login_at: isoSeconds(BASE_SECONDS + 86_400),
    }),
    makeConsoleUser(2, { username: 'bob' }),
    makeConsoleUser(3, {
      username: 'carol',
      role: 'admin',
      last_login_at: isoSeconds(BASE_SECONDS + 90_000),
    }),
    makeConsoleUser(4, { username: 'dave', status: 'disabled' }),
  ];
}

/** One mutating console-user request the mock received. */
export interface RecordedUserMutation {
  /** HTTP method. */
  method: string;
  /** Path below `/admin/api/v1`, e.g. `/console-users/bob/disable`. */
  path: string;
  /** The parsed JSON body. */
  body: unknown;
  /** HTTP status the mock answered with. */
  status: number;
}

let users = defaultUsers();
let mutations: RecordedUserMutation[] = [];
let gate: Promise<void> | null = null;
let duplicateAnswer: { status: number; code: string } = {
  status: 409,
  code: 'slug_conflict',
};
let forcedRefusal: { status: number; code: string; message: string } | null =
  null;
let createdCounter = 0;

/** Test-facing controls and inspection of the console-user mock. */
export const mockConsoleUsers = {
  /** Restores the default data set and forgets everything recorded. */
  reset(): void {
    users = defaultUsers();
    mutations = [];
    gate = null;
    duplicateAnswer = { status: 409, code: 'slug_conflict' };
    forcedRefusal = null;
    createdCounter = 0;
  },
  /** Replaces the data set. */
  seed(next: readonly ConsoleUser[]): void {
    users = next.map((user) => ({ ...user }));
  },
  /** The current data set. */
  get users(): readonly ConsoleUser[] {
    return users;
  },
  /** Finds a user. */
  find(username: string): ConsoleUser | undefined {
    return users.find((user) => user.username === username);
  },
  /** Every mutating request received, oldest first. */
  get mutations(): readonly RecordedUserMutation[] {
    return mutations;
  },
  /**
   * Holds every mutation answer back until the returned function is
   * called, so a test can look at the screen while a request is in
   * flight.
   *
   * @returns Releases the held answers.
   */
  holdMutations(): () => void {
    let release: () => void = () => undefined;
    gate = new Promise<void>((resolve) => {
      release = resolve;
    });
    return () => {
      gate = null;
      release();
    };
  },
  /**
   * Chooses how a duplicate username is refused (the real answer, and the
   * default here, is `409 slug_conflict`), for the client's tolerance of
   * another status or code.
   */
  answerDuplicateWith(status: number, code: string): void {
    duplicateAnswer = { status, code };
  },
  /**
   * Makes the next valid mutation fail with this answer, whatever the
   * data: a server-side rule the list on screen could not predict.
   */
  refuseNextMutation(status: number, code: string, message: string): void {
    forcedRefusal = { status, code, message };
  },
};

/** Message of the last-admin refusal. */
export const LAST_ADMIN_MESSAGE =
  'cannot disable or demote the last active admin';

const USERNAME = /^[a-z0-9][a-z0-9._-]{2,63}$/;
const RESERVED = ['enable', 'disable', 'reset-password'];
const ROLES = ['admin', 'read-only'];
const SORT_FIELDS = ['username', 'created_at'];
const DECLARED = ['page', 'page_size', 'sort_by', 'sort_direction'];

function invalid(message: string): Response {
  return apiErrorResponse(400, 'invalid_request', message);
}

function isAdminSession(): boolean {
  return mockBackend.session?.permissions.includes('console_users:manage') === true;
}

function denied(): Response {
  return apiErrorResponse(403, 'not_authorized', 'permission denied');
}

function parsePositive(raw: string): number | undefined {
  return /^[1-9]\d{0,8}$/.test(raw) ? Number(raw) : undefined;
}

/**
 * Parses a query string the way the strict list parser does.
 *
 * @param search The request's search string.
 * @param declared The names the route accepts.
 * @returns The parameters, or the `400` to answer with.
 */
export function parseDeclaredQuery(
  search: string,
  declared: readonly string[],
): Map<string, string> | Response {
  const text = search.startsWith('?') ? search.slice(1) : search;
  const query = new Map<string, string>();
  if (text === '') {
    return query;
  }
  for (const segment of text.split('&')) {
    if (segment === '') {
      return invalid('empty query parameter');
    }
    const [rawName = '', ...rest] = segment.split('=');
    const name = decodeURIComponent(rawName.replace(/\+/g, ' '));
    if (!declared.includes(name)) {
      return invalid(`unknown query parameter: ${name}`);
    }
    if (query.has(name)) {
      return invalid(`duplicate query parameter: ${name}`);
    }
    query.set(name, decodeURIComponent(rest.join('=').replace(/\+/g, ' ')));
  }
  return query;
}

/**
 * Applies `page` / `page_size` to a row set.
 *
 * @param query Parsed parameters.
 * @param rows Every matching row, in order.
 * @returns The envelope, or the `400` to answer with.
 */
export function paginate<T>(
  query: Map<string, string>,
  rows: readonly T[],
): PageResponse<T> | Response {
  const page = query.has('page') ? parsePositive(query.get('page') ?? '') : 1;
  const size = query.has('page_size')
    ? parsePositive(query.get('page_size') ?? '')
    : 50;
  if (page === undefined) {
    return invalid('page must be an integer >= 1');
  }
  if (size === undefined) {
    return invalid('page_size must be an integer >= 1');
  }
  const pageSize = Math.min(size, 500);
  const offset = (page - 1) * pageSize;
  if (offset > 1_000_000) {
    return invalid('page is out of range');
  }
  return {
    items: rows.slice(offset, offset + pageSize),
    total: rows.length,
    page,
    page_size: pageSize,
  };
}

/** `GET /console-users`. */
export function consoleUsersResponse(request: Request): Response {
  const rejection = rejectUnlessAuthorized(request);
  if (rejection !== null) {
    return rejection;
  }
  if (!isAdminSession()) {
    return denied();
  }
  const limited = rejectIfRateLimited();
  if (limited !== null) {
    return limited;
  }
  const query = parseDeclaredQuery(new URL(request.url).search, DECLARED);
  if (query instanceof Response) {
    return query;
  }
  const sortBy = query.get('sort_by');
  const direction = query.get('sort_direction');
  if ((sortBy === undefined) !== (direction === undefined)) {
    return invalid('sort_by and sort_direction must be supplied together');
  }
  if (sortBy !== undefined && !SORT_FIELDS.includes(sortBy)) {
    return invalid('sort_by is not sortable');
  }
  if (direction !== undefined && direction !== 'asc' && direction !== 'desc') {
    return invalid('sort_direction must be asc or desc');
  }
  const rows = [...users];
  if (sortBy !== undefined) {
    const sign = direction === 'asc' ? 1 : -1;
    rows.sort((left, right) => {
      const a = sortBy === 'username' ? left.username : String(left.created_at);
      const b =
        sortBy === 'username' ? right.username : String(right.created_at);
      if (a === b) {
        return 0;
      }
      return a < b ? -sign : sign;
    });
  }
  const page = paginate(query, rows);
  return page instanceof Response ? page : HttpResponse.json(page);
}

function isPlainObject(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function closedSetProblem(
  body: Record<string, unknown>,
  members: readonly string[],
): string | null {
  for (const key of Object.keys(body)) {
    if (!members.includes(key)) {
      return `${key}: unknown`;
    }
  }
  for (const member of members) {
    if (!(member in body)) {
      return `${member}: missing`;
    }
  }
  return null;
}

function passwordFieldProblem(value: unknown): string | null {
  if (typeof value !== 'string') {
    return 'password: wrong_type';
  }
  const bytes = new TextEncoder().encode(value).length;
  // Names the field only; never the value.
  if (bytes > 1024) {
    return 'password: too_long';
  }
  return bytes < 12 ? 'password' : null;
}

function activeAdmins(): ConsoleUser[] {
  return users.filter(
    (user) => user.role === 'admin' && user.status === 'active',
  );
}

function isLastAdmin(user: ConsoleUser): boolean {
  const admins = activeAdmins();
  return admins.length === 1 && admins[0]?.username === user.username;
}

/** Revokes the target's sessions: the signed-in user's, if it is them. */
function revokeSessionsOf(username: string): void {
  if (mockBackend.session?.username === username) {
    mockBackend.expireSession();
  }
}

/** The operation a mutating route performs. */
export type MockUserOperation =
  | 'create'
  | 'set_role'
  | 'reset_password'
  | 'disable'
  | 'enable';

function apply(
  operation: MockUserOperation,
  username: string,
  body: Record<string, unknown>,
): Response {
  const members: Record<MockUserOperation, readonly string[]> = {
    create: ['username', 'password', 'role'],
    set_role: ['role'],
    reset_password: ['password'],
    disable: [],
    enable: [],
  };
  const shape = closedSetProblem(body, members[operation]);
  if (shape !== null) {
    return invalid(shape);
  }
  if ('role' in body && !ROLES.includes(body.role as string)) {
    return invalid('role: not_in_enum');
  }
  if ('password' in body) {
    const problem = passwordFieldProblem(body.password);
    if (problem !== null) {
      return invalid(problem);
    }
  }
  if (forcedRefusal !== null) {
    const refusal = forcedRefusal;
    forcedRefusal = null;
    return apiErrorResponse(refusal.status, refusal.code, refusal.message);
  }

  if (operation === 'create') {
    const name = body.username;
    if (
      typeof name !== 'string' ||
      !USERNAME.test(name) ||
      RESERVED.includes(name)
    ) {
      return invalid('username');
    }
    if (users.some((user) => user.username === name)) {
      return apiErrorResponse(
        duplicateAnswer.status,
        duplicateAnswer.code,
        'username already exists',
      );
    }
    createdCounter += 1;
    const created = makeConsoleUser(100 + createdCounter, {
      username: name,
      role: body.role as string,
    });
    users = [...users, created];
    return HttpResponse.json(created);
  }

  const target = users.find((user) => user.username === username);
  if (target === undefined) {
    return apiErrorResponse(404, 'not_found', 'user not found');
  }
  let next: ConsoleUser = target;
  if (operation === 'set_role') {
    if (body.role !== 'admin' && isLastAdmin(target)) {
      return invalid(LAST_ADMIN_MESSAGE);
    }
    next = { ...target, role: body.role as string };
    // Only a real change of role signs the user out.
    if (next.role !== target.role) {
      revokeSessionsOf(username);
    }
  } else if (operation === 'disable') {
    if (isLastAdmin(target)) {
      return invalid(LAST_ADMIN_MESSAGE);
    }
    next = { ...target, status: 'disabled' };
    revokeSessionsOf(username);
  } else if (operation === 'enable') {
    next = { ...target, status: 'active' };
  } else {
    revokeSessionsOf(username);
  }
  users = users.map((user) => (user === target ? next : user));
  return HttpResponse.json(next);
}

/**
 * Any mutating console-user route.
 *
 * @param request The request.
 * @param operation What the route does.
 * @param username The decoded `{username}` segment (`''` for create).
 */
export async function consoleUserMutationResponse(
  request: Request,
  operation: MockUserOperation,
  username: string,
): Promise<Response> {
  const url = new URL(request.url);
  const path = url.pathname.replace(/^.*\/admin\/api\/v1/, '');
  const raw: unknown = await request
    .clone()
    .json()
    .catch(() => undefined);
  const answer = async (): Promise<Response> => {
    const rejection = rejectUnlessAuthorized(request);
    if (rejection !== null) {
      return rejection;
    }
    if (!isAdminSession()) {
      return denied();
    }
    const limited = rejectIfMutationRateLimited();
    if (limited !== null) {
      return limited;
    }
    if (
      operation !== 'create' &&
      (!USERNAME.test(username) || RESERVED.includes(username))
    ) {
      return invalid('invalid username');
    }
    if (!isPlainObject(raw)) {
      return invalid('request body must be a JSON object');
    }
    if (gate !== null) {
      await gate;
    }
    return apply(operation, username, raw);
  };
  const response = await answer();
  mutations.push({
    method: request.method,
    path,
    body: raw,
    status: response.status,
  });
  return response;
}
