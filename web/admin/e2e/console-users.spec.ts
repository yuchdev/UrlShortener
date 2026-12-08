import type {
  APIRequestContext,
  BrowserContext,
  Locator,
  Page,
} from '@playwright/test';

import { analyticsUrl, API, backend, SKIP_DESCRIPTION } from './env';
import {
  expect,
  LOGIN_ERROR_INVALID,
  SESSION_COOKIE,
  signInToAnalytics,
  SKIP_SUITE,
  submitLogin,
  test,
} from './fixtures';
import { expectNoHashAnywhere, expectSecretNowhere, watchLeaks } from './leaks';
import {
  activeAdmins,
  createUser,
  freshPassphrase,
  loginStatus,
  openSessionOf,
  patchRole,
  postUserAction,
  recordApiRequests,
  signInAdminApi,
  signInApiAs,
  signInAs,
  uniqueName,
  USERS,
  type Session,
  type TestUser,
} from './users';

/**
 * The Console Users page in a real browser against the REAL backend
 * (Task 07.0/05): create, disable, enable, role change and password reset
 * through the dialogs, and what each of them does to the affected user's
 * live sessions - observed in a second browser signed in as that user.
 *
 * Runs on the second ("analytics") backend, where every mutation of the
 * suite happens. All users are this file's own (`cu-*`, see `users.ts`);
 * the seeded admin is only ever looked at, and asked - twice, in the
 * last-admin test - to do what the server must refuse.
 *
 * Every test signs in afresh: a session of its own, so the per-session
 * mutation budget (30 per minute) is never an issue.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const url = analyticsUrl;
const PAGE_PATH = '/admin/console-users';
const AUTH_ME = `${API}/auth/me`;

let admin: Session;
let newContext: () => Promise<APIRequestContext>;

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

function usersTable(page: Page): Locator {
  return page.getByRole('table', { name: 'Console users' });
}

/** The table row of one user. */
function rowOf(page: Page, username: string): Locator {
  return usersTable(page)
    .getByRole('row')
    .filter({
      has: page.getByRole('button', {
        name: `Reset password of ${username}`,
        exact: true,
      }),
    });
}

function statusLine(page: Page): Locator {
  return page.getByTestId('console-user-status');
}

async function openUsers(page: Page, search = ''): Promise<void> {
  await page.goto(url(`${PAGE_PATH}${search}`));
  await expect(
    page.getByRole('heading', { level: 1, name: 'Console Users' }),
  ).toBeVisible();
  await expect(usersTable(page)).toBeVisible();
}

/** Signs the seeded admin in through the form and opens the page. */
async function openAsAdmin(page: Page, search = ''): Promise<void> {
  await signInToAnalytics(page);
  await openUsers(page, search);
}

/** The value of a context's session cookie. */
async function sessionToken(context: BrowserContext): Promise<string> {
  const cookie = (await context.cookies()).find(
    ({ name }) => name === SESSION_COOKIE,
  );
  expect(cookie, 'the context holds a session cookie').toBeDefined();
  return cookie?.value ?? '';
}

/** `auth/me` status for a session token replayed outside any browser. */
async function replay(token: string): Promise<number> {
  const api = await newContext();
  try {
    const response = await api.get(url(AUTH_ME), {
      headers: { Cookie: `${SESSION_COOKIE}=${token}` },
    });
    return response.status();
  } finally {
    await api.dispose();
  }
}

/**
 * Asserts that a browser whose session the server revoked is thrown back
 * to the login page by its next navigation inside the console.
 */
async function expectBounced(page: Page): Promise<void> {
  await page
    .getByRole('navigation', { name: 'Main navigation' })
    .getByRole('link', { name: 'URL Pairs' })
    .click();
  await expect(page).toHaveURL(url('/admin/login'));
  await expect(page.getByRole('button', { name: 'Sign in' })).toBeVisible();
}

async function fillCreate(
  dialog: Locator,
  username: string,
  entry: string,
  repeat = entry,
): Promise<void> {
  await dialog.getByLabel('Username').fill(username);
  await dialog.getByLabel('Password', { exact: true }).fill(entry);
  await dialog.getByLabel('Repeat password').fill(repeat);
}

async function openCreate(page: Page): Promise<Locator> {
  await page.getByRole('button', { name: 'Create user' }).click();
  const dialog = page.getByRole('dialog', { name: 'Create console user' });
  await expect(dialog).toBeVisible();
  return dialog;
}

test.describe('console users: list and create', () => {
  test('lists the users with paging parameters only, the viewer marked "You"', async ({
    page,
  }) => {
    const { username } = backend();
    await signInToAnalytics(page);
    const requests = recordApiRequests(page);
    const log = watchLeaks(page);
    await openUsers(page);

    await expect(
      usersTable(page).getByRole('columnheader'),
    ).toHaveText([
      /^Username/,
      'Role',
      /^Created At/,
      'Last Login',
      'Status',
      'Actions',
    ]);
    const mine = rowOf(page, username);
    await expect(mine).toContainText('You');
    await expect(mine).toContainText('Admin');
    await expect(mine).toContainText('Active');

    const lists = requests.filter(
      (request) => new URL(request.url()).pathname === USERS,
    );
    expect(lists.length).toBeGreaterThan(0);
    for (const request of lists) {
      expect(request.method()).toBe('GET');
      expect(
        [...new URL(request.url()).searchParams.keys()].sort(),
      ).toEqual(['page', 'page_size']);
    }
    // A summary carries no hash and no id, and the page shows none.
    await expectNoHashAnywhere(page, log);
  });

  test('sorts by username on the server', async ({ page }) => {
    await createUser(admin, url, 'cu-sort-a');
    await createUser(admin, url, 'cu-sort-z');
    await signInToAnalytics(page);
    const requests = recordApiRequests(page);
    await openUsers(page, '?sort_by=username&sort_direction=desc');

    const names = await usersTable(page)
      .locator('tbody tr > td:first-child')
      .allTextContents();
    const plain = names.map((name) => name.replace('You', '').trim());
    expect(plain).toEqual([...plain].sort().reverse());
    const last = requests
      .map((request) => new URL(request.url()))
      .filter(({ pathname }) => pathname === USERS)
      .at(-1);
    expect(Object.fromEntries(last?.searchParams ?? [])).toEqual({
      page: '1',
      page_size: '50',
      sort_by: 'username',
      sort_direction: 'desc',
    });
  });

  test('creates a read-only user through the dialog, who can then sign in', async ({
    page,
    browser,
  }) => {
    const created: TestUser = {
      username: uniqueName('cu-new'),
      passphrase: freshPassphrase(),
      role: 'read-only',
    };
    await signInToAnalytics(page);
    const log = watchLeaks(page);
    await openUsers(page);

    const dialog = await openCreate(page);
    // Read-only is preselected; the fields are new-password fields.
    await expect(dialog.getByLabel('Role')).toHaveValue('read-only');
    for (const label of ['Password', 'Repeat password']) {
      const field = dialog.getByLabel(label, { exact: true });
      await expect(field).toHaveAttribute('type', 'password');
      await expect(field).toHaveAttribute('autocomplete', 'new-password');
    }
    await fillCreate(dialog, created.username, created.passphrase);

    const sent = page.waitForRequest(
      (request) =>
        request.method() === 'POST' && new URL(request.url()).pathname === USERS,
    );
    await dialog.getByRole('button', { name: 'Create user' }).click();
    const request = await sent;

    // Exactly the declared members, with the CSRF token, as JSON.
    const body = request.postDataJSON() as Record<string, unknown>;
    expect(Object.keys(body).sort()).toEqual(['password', 'role', 'username']);
    expect(body).toEqual({
      username: created.username,
      password: created.passphrase,
      role: 'read-only',
    });
    expect(request.headers()['content-type']).toContain('application/json');
    expect(request.headers()['x-csrf-token']).toBe(
      (
        (await (await page.request.get(url(AUTH_ME))).json()) as {
          csrf_token: string;
        }
      ).csrf_token,
    );
    const response = await request.response();
    expect(response?.status()).toBe(200);
    expect(Object.keys((await response?.json()) as object).sort()).toEqual([
      'created_at',
      'role',
      'status',
      'username',
    ]);

    await expect(statusLine(page)).toHaveText(
      `User ${created.username} created.`,
    );
    await expect(dialog).toBeHidden();
    const row = rowOf(page, created.username);
    await expect(row).toContainText('Read-only');
    await expect(row).toContainText('Active');
    await expect(row).not.toContainText('You');

    // The password went into that one request body and stayed nowhere.
    await expectSecretNowhere(page, log, created.passphrase);
    await expectNoHashAnywhere(page, log);

    // The account is real: its owner signs in, in a browser of their own.
    const theirs = await openSessionOf(browser, url, created);
    try {
      await expect(theirs.page.getByTestId('role-badge')).toContainText(
        'Read-only',
      );
    } finally {
      await theirs.context.close();
    }
  });

  test('a password with a quote, a backslash and a tab is stored as typed: its owner signs in with it', async ({
    page,
    browser,
  }) => {
    // Characters JSON must escape on the wire. The server used to store
    // such a password decoded and compare a login against it undecoded:
    // the account could be created and never used (Task 07.0/05 fix).
    const created: TestUser = {
      username: uniqueName('cu-escape'),
      passphrase: `p"w\\d\t${freshPassphrase()}`,
      role: 'read-only',
    };
    await signInToAnalytics(page);
    const log = watchLeaks(page);
    await openUsers(page);

    const dialog = await openCreate(page);
    await fillCreate(dialog, created.username, created.passphrase);
    const sent = page.waitForRequest(
      (request) =>
        request.method() === 'POST' && new URL(request.url()).pathname === USERS,
    );
    await dialog.getByRole('button', { name: 'Create user' }).click();
    const request = await sent;
    // Escaped in the body, and the same password once decoded.
    expect(request.postData()).toContain('p\\"w\\\\d\\t');
    expect((request.postDataJSON() as { password: string }).password).toBe(
      created.passphrase,
    );
    expect((await request.response())?.status()).toBe(200);
    await expect(statusLine(page)).toHaveText(
      `User ${created.username} created.`,
    );
    await expectSecretNowhere(page, log, created.passphrase);

    // Through the login form, in a browser of their own.
    const theirs = await openSessionOf(browser, url, created);
    try {
      await expect(theirs.page.getByTestId('role-badge')).toContainText(
        'Read-only',
      );
    } finally {
      await theirs.context.close();
    }
    // The escapes were decoded, not kept: their spelling is another
    // password, and so is the text without them.
    for (const wrong of [
      created.passphrase.replace('\t', '\\t'),
      created.passphrase.replace('\t', ''),
      created.passphrase.replace('\\', ''),
    ]) {
      expect(
        await loginStatus(newContext, url, created.username, wrong),
      ).toBe(401);
    }
  });

  test('creates an admin only when the role is chosen', async ({ page }) => {
    const created: TestUser = {
      username: uniqueName('cu-adm'),
      passphrase: freshPassphrase(),
      role: 'admin',
    };
    await openAsAdmin(page);
    try {
      const dialog = await openCreate(page);
      await fillCreate(dialog, created.username, created.passphrase);
      await dialog.getByLabel('Role').selectOption('admin');
      await dialog.getByRole('button', { name: 'Create user' }).click();
      await expect(statusLine(page)).toHaveText(
        `User ${created.username} created.`,
      );
      await expect(rowOf(page, created.username)).toContainText('Admin');
      const session = await signInApiAs(
        newContext,
        url,
        created.username,
        created.passphrase,
      );
      expect(session.identity.role).toBe('admin');
      expect(session.identity.permissions).toContain('console_users:manage');
      await session.api.dispose();
    } finally {
      // The seeded admin stays the only active admin of this backend.
      await postUserAction(admin, url, created.username, 'disable');
    }
  });

  test('a username that exists or existed is refused as taken; the password is not kept', async ({
    page,
    problems,
  }) => {
    const taken = await createUser(admin, url, 'cu-dup');
    const retired = await createUser(admin, url, 'cu-gone');
    expect(
      (await postUserAction(admin, url, retired.username, 'disable')).status(),
    ).toBe(200);
    const entry = freshPassphrase();

    await signInToAnalytics(page);
    const log = watchLeaks(page);
    const requests = recordApiRequests(page);
    await openUsers(page);
    problems.expectFailure(409, 'POST', USERS);

    for (const name of [taken.username, retired.username]) {
      const dialog = await openCreate(page);
      await fillCreate(dialog, name, entry);
      await dialog.getByRole('button', { name: 'Create user' }).click();

      const alert = dialog.getByRole('alert');
      await expect(alert).toContainText(
        `Creating user ${name} failed: Username not available`,
      );
      await expect(alert).toContainText('Usernames cannot be reused');
      await expect(alert).toContainText('slug_conflict');
      // Not the URL-pair meaning of that code, nor the server's wording.
      await expect(alert).not.toContainText(/link/i);
      await expect(alert).not.toContainText('username already exists');
      // The name stays for a correction; the password is gone.
      await expect(dialog.getByLabel('Username')).toHaveValue(name);
      await expect(
        dialog.getByLabel('Password', { exact: true }),
      ).toHaveValue('');
      await expect(dialog.getByLabel('Repeat password')).toHaveValue('');
      await expectSecretNowhere(page, log, entry);
      await dialog.getByRole('button', { name: 'Cancel' }).click();
      await expect(dialog).toBeHidden();
    }

    expect(
      requests.filter((request) => request.method() === 'POST'),
    ).toHaveLength(2);
    // Nothing was created or changed.
    await expect(rowOf(page, taken.username)).toHaveCount(1);
    await expect(rowOf(page, retired.username)).toContainText('Disabled');
    expect(
      await loginStatus(newContext, url, taken.username, entry),
    ).toBe(401);
  });

  test('refuses an invalid username or password in the form: nothing is sent', async ({
    page,
  }) => {
    const entry = freshPassphrase();
    await signInToAnalytics(page);
    const requests = recordApiRequests(page);
    await openUsers(page);
    const dialog = await openCreate(page);
    const submit = dialog.getByRole('button', { name: 'Create user' });

    for (const name of ['ab', 'Upper-Case', '.leading-dot', 'has space', 'a/b']) {
      await fillCreate(dialog, name, entry);
      await submit.click();
      await expect(dialog.getByText(/^Not a valid username\./)).toBeVisible();
    }
    for (const name of ['enable', 'disable', 'reset-password']) {
      await fillCreate(dialog, name, entry);
      await submit.click();
      await expect(
        dialog.getByText(`"${name}" is reserved and cannot be a username.`),
      ).toBeVisible();
    }

    const name = uniqueName('cu-never');
    await fillCreate(dialog, name, 'k'.repeat(11));
    await submit.click();
    await expect(
      dialog.getByText('Too short: 11 bytes, at least 12 are required.'),
    ).toBeVisible();
    await fillCreate(dialog, name, 'k'.repeat(1025));
    await submit.click();
    await expect(
      dialog.getByText('Too long: 1025 bytes, at most 1024 are allowed.'),
    ).toBeVisible();
    // Bytes, not characters: 6 two-byte characters are long enough ...
    await dialog.getByLabel('Password', { exact: true }).fill('é'.repeat(6));
    await expect(dialog.getByText(/^Length: 12 bytes\./)).toBeVisible();
    // ... and a repeat that differs is refused.
    await fillCreate(dialog, name, entry, `${entry}x`);
    await submit.click();
    await expect(
      dialog.getByText('The two entries are not the same.'),
    ).toBeVisible();

    await expect(dialog).toBeVisible();
    expect(requests.filter((request) => request.method() !== 'GET')).toEqual([]);
    await dialog.getByRole('button', { name: 'Cancel' }).click();
    await expect(rowOf(page, name)).toHaveCount(0);
  });
});

test.describe('console users: lifecycle and session revocation', () => {
  test('disable signs the user out everywhere and blocks sign-in; enable restores sign-in, not the session', async ({
    page,
    browser,
  }) => {
    const user = await createUser(admin, url, 'cu-toggle');
    const theirs = await openSessionOf(browser, url, user);
    try {
      const token = await sessionToken(theirs.context);
      expect(await replay(token)).toBe(200);

      await openAsAdmin(page);
      const requests = recordApiRequests(page);
      await page
        .getByRole('button', { name: `Disable ${user.username}`, exact: true })
        .click();
      const dialog = page.getByRole('dialog', { name: 'Disable this user?' });
      // The confirmation names the target and nothing is sent before it.
      await expect(dialog).toContainText(user.username);
      await expect(dialog).not.toContainText('This is your own account');
      expect(requests.filter((request) => request.method() !== 'GET')).toEqual(
        [],
      );
      const disabling = page.waitForRequest(
        (request) =>
          new URL(request.url()).pathname === `${USERS}/${user.username}/disable`,
      );
      await dialog.getByRole('button', { name: 'Disable user' }).click();
      const request = await disabling;
      expect(request.method()).toBe('POST');
      expect(request.postDataJSON()).toEqual({});
      await expect(statusLine(page)).toHaveText(
        `User ${user.username} disabled.`,
      );
      await expect(rowOf(page, user.username)).toContainText('Disabled');

      // Their session is dead at once, in their browser and replayed.
      expect(await replay(token)).toBe(401);
      await expectBounced(theirs.page);
      // And the right password no longer signs them in.
      await submitLogin(theirs.page, user.username, user.passphrase);
      await expect(theirs.page.getByRole('alert')).toHaveText(
        LOGIN_ERROR_INVALID,
      );

      // Enable: the same confirmation pattern.
      await page
        .getByRole('button', { name: `Enable ${user.username}`, exact: true })
        .click();
      const enable = page.getByRole('dialog', { name: 'Enable this user?' });
      await expect(enable).toContainText(user.username);
      await enable.getByRole('button', { name: 'Enable user' }).click();
      await expect(statusLine(page)).toHaveText(
        `User ${user.username} enabled.`,
      );
      await expect(rowOf(page, user.username)).toContainText('Active');

      // Enabling resurrects no session ...
      expect(await replay(token)).toBe(401);
      // ... but the user can sign in again.
      await signInAs(theirs.page, url, user);
      expect(
        requests
          .filter((sent) => sent.method() !== 'GET')
          .map((sent) => new URL(sent.url()).pathname),
      ).toEqual([
        `${USERS}/${user.username}/disable`,
        `${USERS}/${user.username}/enable`,
      ]);
    } finally {
      await theirs.context.close();
    }
  });

  test('a role change is confirmed, shown after the server answered, and ends the user\'s sessions', async ({
    page,
    browser,
  }) => {
    const user = await createUser(admin, url, 'cu-role');
    const theirs = await openSessionOf(browser, url, user);
    try {
      const before = await sessionToken(theirs.context);
      await expect(
        theirs.page
          .getByRole('navigation', { name: 'Main navigation' })
          .getByRole('link', { name: 'Console Users' }),
      ).toHaveCount(0);

      await openAsAdmin(page);
      await page
        .getByRole('button', {
          name: `Change role of ${user.username} to Admin`,
          exact: true,
        })
        .click();
      const promote = page.getByRole('dialog', {
        name: "Change this user's role?",
      });
      await expect(promote).toContainText(user.username);
      await expect(promote).toContainText('Admin');
      const patching = page.waitForRequest(
        (request) =>
          new URL(request.url()).pathname === `${USERS}/${user.username}`,
      );
      await promote.getByRole('button', { name: 'Make Admin' }).click();
      const request = await patching;
      expect(request.method()).toBe('PATCH');
      expect(request.postDataJSON()).toEqual({ role: 'admin' });
      await expect(statusLine(page)).toHaveText(
        `${user.username} is now Admin.`,
      );
      await expect(rowOf(page, user.username)).toContainText('Admin');

      // The promoted user's old session is gone; a new one is an admin's.
      expect(await replay(before)).toBe(401);
      await expectBounced(theirs.page);
      await signInAs(theirs.page, url, user);
      await expect(theirs.page.getByTestId('role-badge')).toContainText('Admin');
      await expect(
        theirs.page
          .getByRole('navigation', { name: 'Main navigation' })
          .getByRole('link', { name: 'Console Users' }),
      ).toBeVisible();
      const asAdmin = await sessionToken(theirs.context);

      // Demote again.
      await page
        .getByRole('button', {
          name: `Change role of ${user.username} to Read-only`,
          exact: true,
        })
        .click();
      const demote = page.getByRole('dialog', {
        name: "Change this user's role?",
      });
      await expect(demote).toContainText('Read-only');
      await demote.getByRole('button', { name: 'Make Read-only' }).click();
      await expect(statusLine(page)).toHaveText(
        `${user.username} is now Read-only.`,
      );
      await expect(rowOf(page, user.username)).toContainText('Read-only');
      // The admin session did not survive the demotion.
      expect(await replay(asAdmin)).toBe(401);
      await expectBounced(theirs.page);
    } finally {
      await theirs.context.close();
      // Whatever happened above: no second active admin is left behind.
      await patchRole(admin, url, user.username, 'read-only');
    }
  });

  test('a password reset ends the user\'s sessions and retires the old password', async ({
    page,
    browser,
  }) => {
    const user = await createUser(admin, url, 'cu-reset');
    const next = freshPassphrase();
    const theirs = await openSessionOf(browser, url, user);
    try {
      const token = await sessionToken(theirs.context);

      await signInToAnalytics(page);
      const log = watchLeaks(page);
      await openUsers(page);
      await page
        .getByRole('button', {
          name: `Reset password of ${user.username}`,
          exact: true,
        })
        .click();
      const dialog = page.getByRole('dialog', {
        name: "Reset this user's password?",
      });
      await expect(dialog).toContainText(user.username);
      await expect(dialog).not.toContainText('This is your own account');
      for (const label of ['New password', 'Repeat new password']) {
        await expect(dialog.getByLabel(label, { exact: true })).toHaveAttribute(
          'autocomplete',
          'new-password',
        );
      }
      await dialog.getByLabel('New password', { exact: true }).fill(next);
      await dialog.getByLabel('Repeat new password').fill(next);
      const resetting = page.waitForRequest(
        (request) =>
          new URL(request.url()).pathname ===
          `${USERS}/${user.username}/reset-password`,
      );
      await dialog.getByRole('button', { name: 'Reset password' }).click();
      const request = await resetting;
      expect(request.method()).toBe('POST');
      expect(request.postDataJSON()).toEqual({ password: next });
      await expect(statusLine(page)).toHaveText(
        `Password of ${user.username} reset.`,
      );
      await expect(dialog).toBeHidden();
      await expectSecretNowhere(page, log, next);

      // The acting admin is still signed in ...
      await expect(usersTable(page)).toBeVisible();
      // ... the user is not, and only the new password works.
      expect(await replay(token)).toBe(401);
      await expectBounced(theirs.page);
      expect(
        await loginStatus(newContext, url, user.username, user.passphrase),
      ).toBe(401);
      await signInAs(theirs.page, url, {
        username: user.username,
        passphrase: next,
      });
    } finally {
      await theirs.context.close();
    }
  });

  test('resetting one\'s own password signs out every session of that admin and lands on login', async ({
    page,
    problems,
  }) => {
    // An admin of this test's own: the seeded one keeps its password.
    const self = await createUser(admin, url, 'cu-self', 'admin');
    const next = freshPassphrase();
    try {
      const other = await signInApiAs(
        newContext,
        url,
        self.username,
        self.passphrase,
      );
      await signInAs(page, url, self);
      const log = watchLeaks(page);
      await openUsers(page);
      await expect(rowOf(page, self.username)).toContainText('You');
      // The list is read again after the change - by then without a
      // session: that `401` is what sends the console to the login page.
      problems.expectFailure(401, 'GET', USERS);

      await page
        .getByRole('button', {
          name: `Reset password of ${self.username}`,
          exact: true,
        })
        .click();
      const dialog = page.getByRole('dialog', {
        name: "Reset this user's password?",
      });
      await expect(dialog).toContainText(
        'This is your own account: this will sign you out.',
      );
      await dialog.getByLabel('New password', { exact: true }).fill(next);
      await dialog.getByLabel('Repeat new password').fill(next);
      await dialog.getByRole('button', { name: 'Reset password' }).click();

      await expect(page).toHaveURL(url('/admin/login'));
      await expect(page.getByTestId('sign-out-notice')).toHaveText(
        'Your password was changed. Sign in again with the new password.',
      );
      await expectSecretNowhere(page, log, next);
      // The other session of the same admin is gone as well.
      expect((await other.api.get(url(AUTH_ME))).status()).toBe(401);
      await other.api.dispose();

      // The old password is refused, the new one works.
      await submitLogin(page, self.username, self.passphrase);
      await expect(page.getByRole('alert')).toHaveText(LOGIN_ERROR_INVALID);
      await submitLogin(page, self.username, next);
      await expect(page).toHaveURL(url('/admin/dashboard'));
      await expect(page.getByTestId('role-badge')).toContainText('Admin');
    } finally {
      await postUserAction(admin, url, self.username, 'disable');
    }
  });

  test('disabling one\'s own account is flagged, signs the admin out and says why', async ({
    page,
    problems,
  }) => {
    const self = await createUser(admin, url, 'cu-bye', 'admin');
    try {
      await signInAs(page, url, self);
      await openUsers(page);
      problems.expectFailure(401, 'GET', USERS);

      await page
        .getByRole('button', { name: `Disable ${self.username}`, exact: true })
        .click();
      const dialog = page.getByRole('dialog', { name: 'Disable this user?' });
      await expect(dialog).toContainText(
        'This is your own account: this will sign you out',
      );
      await dialog.getByRole('button', { name: 'Disable user' }).click();

      await expect(page).toHaveURL(url('/admin/login'));
      await expect(page.getByTestId('sign-out-notice')).toHaveText(
        'Your account was disabled, so you have been signed out.',
      );
      await submitLogin(page, self.username, self.passphrase);
      await expect(page.getByRole('alert')).toHaveText(LOGIN_ERROR_INVALID);
    } finally {
      await postUserAction(admin, url, self.username, 'disable');
    }
  });
});

test.describe('console users: the last active admin', () => {
  test('cannot be disabled or demoted: the console says so, and the server refuses', async ({
    page,
    problems,
  }) => {
    const { username } = backend();
    // The precondition everything below rests on. Were another admin
    // active, the two requests further down would SUCCEED and lock the
    // suite out of this backend - so stop here instead.
    expect(await activeAdmins(admin, url)).toEqual([username]);
    await createUser(admin, url, 'cu-filler');

    // 1. With every user on screen the console knows, and offers nothing.
    await signInToAnalytics(page);
    const requests = recordApiRequests(page);
    await openUsers(page, '?page_size=500');
    const mine = rowOf(page, username);
    await expect(mine).toContainText(
      'The only active admin cannot be disabled or demoted.',
    );
    const disable = page.getByRole('button', {
      name: `Disable ${username}`,
      exact: true,
    });
    const demote = page.getByRole('button', {
      name: `Change role of ${username} to Read-only`,
      exact: true,
    });
    for (const control of [disable, demote]) {
      await expect(control).toHaveAttribute('aria-disabled', 'true');
      // `aria-disabled` keeps the control focusable; pressing it anyway
      // (Playwright would otherwise wait for it to become enabled) must
      // do nothing.
      await control.click({ force: true });
      await expect(page.getByRole('dialog')).toHaveCount(0);
    }
    expect(requests.filter((request) => request.method() !== 'GET')).toEqual(
      [],
    );

    // 2. With one row per page the console cannot know (other users lie
    //    outside the page): the controls work, and the SERVER refuses.
    await openUsers(page, '?page_size=1');
    await expect(rowOf(page, username)).toHaveCount(1);
    await expect(disable).not.toHaveAttribute('aria-disabled', 'true');
    problems.expectFailure(400, 'POST', `${USERS}/${username}/disable`);
    problems.expectFailure(400, 'PATCH', `${USERS}/${username}`);

    await disable.click();
    const disabling = page.getByRole('dialog', { name: 'Disable this user?' });
    await expect(disabling).toContainText('This is your own account');
    await disabling.getByRole('button', { name: 'Disable user' }).click();
    const refusedDisable = disabling.getByRole('alert');
    await expect(refusedDisable).toContainText(
      `Disabling user ${username} failed: Invalid request`,
    );
    await expect(refusedDisable).toContainText(
      'cannot disable or demote the last active admin',
    );
    await disabling.getByRole('button', { name: 'Cancel' }).click();

    await demote.click();
    const demoting = page.getByRole('dialog', {
      name: "Change this user's role?",
    });
    await expect(demoting).toContainText('you will lose admin access');
    await demoting.getByRole('button', { name: 'Make Read-only' }).click();
    const refusedDemote = demoting.getByRole('alert');
    await expect(refusedDemote).toContainText(
      `Changing the role of ${username} failed: Invalid request`,
    );
    await expect(refusedDemote).toContainText(
      'cannot disable or demote the last active admin',
    );
    await demoting.getByRole('button', { name: 'Cancel' }).click();

    // Nothing changed: still an active admin, still signed in.
    await expect(rowOf(page, username)).toContainText('Admin');
    await expect(rowOf(page, username)).toContainText('Active');
    expect(await activeAdmins(admin, url)).toEqual([username]);
    expect((await page.request.get(url(AUTH_ME))).status()).toBe(200);
  });
});
