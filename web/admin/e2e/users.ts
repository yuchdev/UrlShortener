import { randomBytes } from 'node:crypto';

import type {
  APIRequestContext,
  APIResponse,
  Browser,
  BrowserContext,
  Page,
  Request,
} from '@playwright/test';

import { API, backend } from './env';
import { expect, submitLogin } from './fixtures';

/**
 * Console users of the e2e suite (Task 07.0): created on the REAL backend
 * through `POST /admin/api/v1/console-users`, with secrets generated per
 * run and never written anywhere.
 *
 * Isolation rules every spec follows:
 *
 *  - a spec file creates its own users, under its own name prefix
 *    (`cu-` console-users, `ro-` readonly-permissions, `al-` audit-log,
 *    `ct-` contract, `lv-` link-analytics-contract), and signs in only as
 *    those and as the seeded admin.
 *    The login throttle counts per peer AND per username, and a disabled
 *    or re-keyed user of one spec must not be another spec's login;
 *  - the seeded admin (`e2eadmin`) is never disabled, demoted or given a
 *    new password: every other spec signs in as it. A test that needs to
 *    do such a thing to "itself" does it to an admin it created, and
 *    disables that admin again afterwards so that the seeded one stays
 *    the only active admin (which the last-admin tests rely on);
 *  - usernames are never reused by the server, so every name carries a
 *    random suffix: a retried or restarted worker cannot collide.
 */

/** Which backend a helper talks to: `appUrl` or `analyticsUrl`. */
export type Target = (path: string) => string;

/** A console-user role on the wire. */
export type Role = 'admin' | 'read-only';

/** A console user this run created. */
export interface TestUser {
  /** Login name (lower case, with a random suffix). */
  username: string;
  /** Its current sign-in secret; generated here, known to nobody else. */
  passphrase: string;
  /** Its role at creation. */
  role: Role;
}

/** A signed-in HTTP session (its own cookie jar, its own budgets). */
export interface Session {
  /** The context holding the session cookie. Dispose it after use. */
  api: APIRequestContext;
  /** The session's CSRF token. */
  csrf: string;
  /** The identity the server reported at login. */
  identity: { username: string; role: string; permissions: string[] };
}

/** The user summary `user.*` returns. */
export interface UserSummary {
  username: string;
  role: string;
  status: string;
  created_at: string;
  last_login_at?: string;
}

/** The error envelope of the admin listener. */
export interface ErrorBody {
  error: { code: string; message: string; request_id: string };
}

/** Path of the console-user collection. */
export const USERS = `${API}/console-users`;
/** Path of the audit log. */
export const AUDIT = `${API}/audit-log`;

/**
 * Generates a sign-in secret: 24 URL-safe characters (24 bytes), inside
 * the server's 12-1024 byte rule.
 *
 * @returns The secret. It exists in this process only.
 */
export function freshPassphrase(): string {
  return randomBytes(18).toString('base64url');
}

/**
 * Builds a username that is valid, lower-case and unique for this run.
 *
 * @param prefix The spec's prefix plus a purpose, e.g. `cu-toggle`.
 * @returns E.g. `cu-toggle-3fa91c`.
 */
export function uniqueName(prefix: string): string {
  return `${prefix}-${randomBytes(3).toString('hex')}`;
}

/** Headers of a mutating request of a session. */
export function mutationHeaders(session: Pick<Session, 'csrf'>): Record<string, string> {
  return { 'Content-Type': 'application/json', 'X-CSRF-Token': session.csrf };
}

/**
 * Signs in over plain HTTP.
 *
 * @param newContext `playwright.request.newContext` of the test.
 * @param url The backend.
 * @param username Login name.
 * @param passphrase Sign-in secret.
 * @returns The session.
 * @throws When the server does not answer `200`.
 */
export async function signInApiAs(
  newContext: () => Promise<APIRequestContext>,
  url: Target,
  username: string,
  passphrase: string,
): Promise<Session> {
  const api = await newContext();
  const login = await api.post(url(`${API}/auth/login`), {
    headers: { 'Content-Type': 'application/json' },
    data: { username, password: passphrase },
  });
  expect(login.status(), `login of ${username} on ${url('')}`).toBe(200);
  const body = (await login.json()) as Session['identity'] & {
    csrf_token: string;
  };
  return {
    api,
    csrf: body.csrf_token,
    identity: {
      username: body.username,
      role: body.role,
      permissions: body.permissions,
    },
  };
}

/**
 * Signs the seeded admin in over plain HTTP: a session of its own.
 *
 * @param newContext `playwright.request.newContext` of the test.
 * @param url The backend.
 * @returns The session.
 */
export function signInAdminApi(
  newContext: () => Promise<APIRequestContext>,
  url: Target,
): Promise<Session> {
  const { username, passphrase } = backend();
  return signInApiAs(newContext, url, username, passphrase);
}

/**
 * The status of a login attempt, without keeping a session.
 *
 * @param newContext `playwright.request.newContext` of the test.
 * @param url The backend.
 * @param username Login name.
 * @param passphrase Sign-in secret.
 * @returns The HTTP status (`200`, `401`, `429`).
 */
export async function loginStatus(
  newContext: () => Promise<APIRequestContext>,
  url: Target,
  username: string,
  passphrase: string,
): Promise<number> {
  const api = await newContext();
  try {
    const login = await api.post(url(`${API}/auth/login`), {
      headers: { 'Content-Type': 'application/json' },
      data: { username, password: passphrase },
    });
    return login.status();
  } finally {
    await api.dispose();
  }
}

/**
 * `POST /console-users` as the console sends it.
 *
 * @param admin An Admin session.
 * @param url The backend of that session.
 * @param user Username, secret and role.
 * @returns The raw response.
 */
export function postUser(
  admin: Session,
  url: Target,
  user: TestUser,
): Promise<APIResponse> {
  return admin.api.post(url(USERS), {
    headers: mutationHeaders(admin),
    data: { username: user.username, password: user.passphrase, role: user.role },
  });
}

/**
 * Creates a console user with a fresh name and secret.
 *
 * @param admin An Admin session.
 * @param url The backend of that session.
 * @param prefix Name prefix, e.g. `ro-reader`.
 * @param role The role; read-only unless stated.
 * @returns The user, with the secret needed to sign in as it.
 * @throws When the server does not answer `200` with the summary.
 */
export async function createUser(
  admin: Session,
  url: Target,
  prefix: string,
  role: Role = 'read-only',
): Promise<TestUser> {
  const user: TestUser = {
    username: uniqueName(prefix),
    passphrase: freshPassphrase(),
    role,
  };
  const response = await postUser(admin, url, user);
  expect(response.status(), `create ${user.username}`).toBe(200);
  expect(((await response.json()) as UserSummary).username).toBe(user.username);
  return user;
}

/**
 * `POST /console-users/{username}/{disable|enable}` with `{}`.
 *
 * @param admin An Admin session.
 * @param url The backend of that session.
 * @param username The user.
 * @param action What to do.
 * @returns The raw response.
 */
export function postUserAction(
  admin: Session,
  url: Target,
  username: string,
  action: 'disable' | 'enable',
): Promise<APIResponse> {
  return admin.api.post(url(`${USERS}/${username}/${action}`), {
    headers: mutationHeaders(admin),
    data: {},
  });
}

/**
 * `PATCH /console-users/{username}` with `{role}`.
 *
 * @param admin An Admin session.
 * @param url The backend of that session.
 * @param username The user.
 * @param role The new role (any string, for the refusal cases).
 * @returns The raw response.
 */
export function patchRole(
  admin: Session,
  url: Target,
  username: string,
  role: string,
): Promise<APIResponse> {
  return admin.api.patch(url(`${USERS}/${username}`), {
    headers: mutationHeaders(admin),
    data: { role },
  });
}

/**
 * `POST /console-users/{username}/reset-password` with `{password}`.
 *
 * @param admin An Admin session.
 * @param url The backend of that session.
 * @param username The user.
 * @param passphrase The new secret.
 * @returns The raw response.
 */
export function postReset(
  admin: Session,
  url: Target,
  username: string,
  passphrase: string,
): Promise<APIResponse> {
  return admin.api.post(url(`${USERS}/${username}/reset-password`), {
    headers: mutationHeaders(admin),
    data: { password: passphrase },
  });
}

/**
 * Every console user of a backend (the list is small: one page).
 *
 * @param admin An Admin session.
 * @param url The backend of that session.
 * @returns All user summaries.
 */
export async function listUsers(
  admin: Session,
  url: Target,
): Promise<UserSummary[]> {
  const response = await admin.api.get(url(`${USERS}?page_size=500`));
  expect(response.status(), 'console-user list').toBe(200);
  const body = (await response.json()) as { items: UserSummary[]; total: number };
  expect(body.items).toHaveLength(body.total);
  return body.items;
}

/**
 * The usernames of the active admins of a backend.
 *
 * @param admin An Admin session.
 * @param url The backend of that session.
 * @returns Their names, sorted.
 */
export async function activeAdmins(admin: Session, url: Target): Promise<string[]> {
  return (await listUsers(admin, url))
    .filter((user) => user.role === 'admin' && user.status === 'active')
    .map((user) => user.username)
    .sort();
}

/**
 * Signs a user in through the login form and waits for the dashboard.
 *
 * @param page A page of a context without a session.
 * @param url The backend.
 * @param user Login name and secret.
 */
export async function signInAs(
  page: Page,
  url: Target,
  user: Pick<TestUser, 'username' | 'passphrase'>,
): Promise<void> {
  await page.goto(url('/admin/login'));
  await submitLogin(page, user.username, user.passphrase);
  await expect(page).toHaveURL(url('/admin/dashboard'));
  await expect(
    page.getByRole('heading', { level: 1, name: 'Dashboard' }),
  ).toBeVisible();
  await expect(page.getByTestId('username')).toContainText(user.username);
}

/**
 * Opens a second browser (its own cookie jar) and signs a user in there.
 *
 * @param browser The test's browser.
 * @param url The backend.
 * @param user Login name and secret.
 * @returns The context (close it after use) and its page, on the dashboard.
 */
export async function openSessionOf(
  browser: Browser,
  url: Target,
  user: Pick<TestUser, 'username' | 'passphrase'>,
): Promise<{ context: BrowserContext; page: Page }> {
  const context = await browser.newContext();
  const page = await context.newPage();
  await signInAs(page, url, user);
  return { context, page };
}

/**
 * Records every request a page sends to the admin API, minus the session
 * ones (`/auth/*`).
 *
 * @param page The page.
 * @returns The live list, oldest first.
 */
export function recordApiRequests(page: Page): Request[] {
  const requests: Request[] = [];
  page.on('request', (request) => {
    const { pathname } = new URL(request.url());
    if (pathname.startsWith(`${API}/`) && !pathname.startsWith(`${API}/auth/`)) {
      requests.push(request);
    }
  });
  return requests;
}

/**
 * Asserts the single error envelope `{error:{code,message,request_id}}`.
 *
 * @param response The response.
 * @param status The expected HTTP status.
 * @param code The expected `error.code`.
 * @returns `error.message`.
 */
export async function expectApiError(
  response: APIResponse,
  status: number,
  code: string,
): Promise<string> {
  expect(response.status()).toBe(status);
  expect(response.headers()['content-type']).toContain('application/json');
  expect(response.headers()['cache-control']).toBe('no-store');
  const body = (await response.json()) as ErrorBody;
  expect(Object.keys(body)).toEqual(['error']);
  expect(Object.keys(body.error).sort()).toEqual([
    'code',
    'message',
    'request_id',
  ]);
  expect(body.error.code).toBe(code);
  expect(body.error.request_id).not.toBe('');
  return body.error.message;
}
