import type {
  APIRequestContext,
  BrowserContext,
  Page,
} from '@playwright/test';

import { API, appUrl, SKIP_DESCRIPTION } from './env';
import {
  ADMIN_NAV_LABELS,
  expect,
  READ_ONLY_NAV_LABELS,
  signInAsAdmin,
  SKIP_SUITE,
  test,
} from './fixtures';
import { expectNoHashAnywhere, expectSecretNowhere, watchLeaks } from './leaks';
import { ACTIVE_LINKS, DELETED_LINK } from './seed';
import {
  AUDIT,
  expectApiError,
  freshPassphrase,
  listUsers,
  mutationHeaders,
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
 * The read-only role, for real (Task 07.0/05, ruling 11): a read-only
 * console user is created THROUGH THE CONSOLE on the real backend, signs
 * in in a real browser, and everything Tasks 01.0-05.0 could only assert
 * against a mocked identity is asserted against the real admin router:
 *
 *  - the navigation and the Admin-only pages (console users, audit log,
 *    identity explorer): nothing offered, and a deep link sends nothing;
 *  - every `user.*` route, the audit log, a URL-pair mutation and the
 *    `status=all|deleted` views are refused with `403 not_authorized`;
 *  - the link lists and the link page offer no control that would need
 *    `url_pairs:write`, and never ask for a view the role cannot have.
 *
 * Since Task 05.0/05 the identity explorer's routes are real as well:
 * all fifteen (and the visitors of a link) refuse the role with `403
 * not_authorized`, a console that is wrongly told it is an admin gets
 * exactly that refusal on the explorer's pages, and every refused read is
 * on record in the audit log, without a value.
 *
 * Runs on the first backend (its links are never changed; the role's
 * refusals are proven to have changed nothing there either). The tests
 * depend on the first one - it creates the user - so the file is serial.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);
test.describe.configure({ mode: 'serial' });

const url = appUrl;
const AUTH_ME = `${API}/auth/me`;
const ACTIVE_SLUG = ACTIVE_LINKS[0]?.slug ?? 'e2e-01';
const GONE_SLUG = DELETED_LINK.slug;

/** What the real `auth.me` lists for the read-only role, in its order. */
const READ_ONLY_PERMISSIONS = [
  'analytics:read',
  'url_pairs:read',
  'settings:read',
  'exports:create_aggregate',
];

/**
 * A well-formed surrogate id nobody has. The console's deep links below
 * never reach a server; the direct requests do, and are refused before
 * the server would look anything up.
 */
const SOME_ID = '0123456789abcdef0123456789abcdef';

/** The fifteen identity routes: per collection the list, a record, three relations. */
const IDENTITY_COLLECTIONS = [
  ['visitor', `${API}/visitor-profiles`, ['events', 'fingerprints', 'ips']],
  ['fingerprint', `${API}/fingerprints`, ['events', 'ips', 'regenerations']],
  ['ip', `${API}/ips`, ['events', 'fingerprints', 'visitors']],
] as const;
const IDENTITY_ROUTES = IDENTITY_COLLECTIONS.flatMap(([, path, relations]) => [
  path,
  `${path}/${SOME_ID}`,
  ...relations.map((relation) => `${path}/${SOME_ID}/${relation}`),
]);

let newContext: () => Promise<APIRequestContext>;
let admin: Session;
/** The read-only user the first test creates through the console. */
let reader: TestUser | undefined;
let readerSession: Session | undefined;
let readerCookies: Awaited<ReturnType<BrowserContext['cookies']>> = [];

test.beforeAll(async ({ playwright }) => {
  if (SKIP_SUITE()) {
    return;
  }
  newContext = () => playwright.request.newContext();
  admin = await signInAdminApi(newContext, url);
});

test.afterAll(async () => {
  await admin.api.dispose();
  await readerSession?.api.dispose();
});

function theReader(): TestUser {
  if (reader === undefined) {
    throw new Error('the read-only user was not created (first test failed)');
  }
  return reader;
}

/** One HTTP session of the read-only user, opened on first use. */
async function readerApi(): Promise<Session> {
  if (readerSession === undefined) {
    const user = theReader();
    readerSession = await signInApiAs(
      newContext,
      url,
      user.username,
      user.passphrase,
    );
  }
  return readerSession;
}

/**
 * Gives a browser context the read-only user's session: one login for the
 * whole file (a browser session of its own, apart from {@link readerApi}).
 */
async function actAsReader(
  context: BrowserContext,
  browser: { newContext: () => Promise<BrowserContext> },
): Promise<void> {
  if (readerCookies.length === 0) {
    const user = theReader();
    const scratch = await browser.newContext();
    try {
      const login = await scratch.request.post(url(`${API}/auth/login`), {
        headers: { 'Content-Type': 'application/json' },
        data: { username: user.username, password: user.passphrase },
      });
      expect(login.status()).toBe(200);
      readerCookies = await scratch.cookies();
    } finally {
      await scratch.close();
    }
  }
  await context.addCookies(readerCookies);
}

function mainNav(page: Page) {
  return page.getByRole('navigation', { name: 'Main navigation' });
}

test('an admin creates the read-only user through the console', async ({
  page,
}) => {
  const created: TestUser = {
    username: uniqueName('ro-reader'),
    passphrase: freshPassphrase(),
    role: 'read-only',
  };
  await signInAsAdmin(page);
  const log = watchLeaks(page);
  await mainNav(page).getByRole('link', { name: 'Console Users' }).click();
  await expect(
    page.getByRole('heading', { level: 1, name: 'Console Users' }),
  ).toBeVisible();

  await page.getByRole('button', { name: 'Create user' }).click();
  const dialog = page.getByRole('dialog', { name: 'Create console user' });
  await dialog.getByLabel('Username').fill(created.username);
  // Read-only is what the dialog proposes: nothing to choose.
  await expect(dialog.getByLabel('Role')).toHaveValue('read-only');
  await dialog.getByLabel('Password', { exact: true }).fill(created.passphrase);
  await dialog.getByLabel('Repeat password').fill(created.passphrase);
  await dialog.getByRole('button', { name: 'Create user' }).click();

  await expect(page.getByTestId('console-user-status')).toHaveText(
    `User ${created.username} created.`,
  );
  await expectSecretNowhere(page, log, created.passphrase);
  expect(
    (await listUsers(admin, url)).find(
      (user) => user.username === created.username,
    ),
  ).toMatchObject({ role: 'read-only', status: 'active' });
  reader = created;
});

test('the read-only user signs in: dashboard, role badge, and a navigation without the Admin-only areas', async ({
  page,
  problems,
}) => {
  const user = theReader();
  await signInAs(page, url, user);

  await expect(page).toHaveURL(url('/admin/dashboard'));
  await expect(page.getByTestId('role-badge')).toContainText('Read-only');
  await expect(mainNav(page).getByRole('link')).toHaveText([
    ...READ_ONLY_NAV_LABELS,
  ]);
  for (const label of ADMIN_NAV_LABELS.filter(
    (item) => !(READ_ONLY_NAV_LABELS as readonly string[]).includes(item),
  )) {
    await expect(mainNav(page).getByRole('link', { name: label })).toHaveCount(
      0,
    );
  }

  // The hint the navigation follows is the server's, exactly.
  const me = (await (await page.request.get(url(AUTH_ME))).json()) as {
    username: string;
    role: string;
    permissions: string[];
  };
  expect(me.username).toBe(user.username);
  expect(me.role).toBe('read-only');
  expect(me.permissions).toEqual(READ_ONLY_PERMISSIONS);

  // The dashboard itself works for this role: nothing was refused.
  expect(problems.failedResponses).toEqual([]);
  expect(problems.consoleErrors).toEqual([]);
  expect(problems.cspViolations).toEqual([]);
});

test.describe('Admin-only pages opened by address', () => {
  const PAGES = [
    ['/admin/console-users', 'console user management'],
    ['/admin/console-users?page=2&sort_by=username&sort_direction=asc', 'console user management'],
    ['/admin/audit-log', 'the audit log'],
    ['/admin/audit-log?user=e2eadmin&action=login.success', 'the audit log'],
    ['/admin/visitor-profiles', 'the identity explorer'],
    [`/admin/visitor-profiles/${SOME_ID}`, 'the identity explorer'],
    ['/admin/fingerprints', 'the identity explorer'],
    [`/admin/fingerprints/${SOME_ID}`, 'the identity explorer'],
    ['/admin/ips', 'the identity explorer'],
    [`/admin/ips/${SOME_ID}`, 'the identity explorer'],
  ] as const;

  test('show "Not available" and send no request at all', async ({
    page,
    context,
    browser,
  }) => {
    await actAsReader(context, browser);
    const requests = recordApiRequests(page);
    for (const [path, area] of PAGES) {
      await page.goto(url(path));
      const main = page.getByRole('main');
      await expect(main.getByText('Not available')).toBeVisible();
      await expect(
        main.getByText(`Your role does not include ${area}.`),
      ).toBeVisible();
      // Not a frame around an empty page: no heading, table or control.
      await expect(main.getByRole('heading', { level: 1 })).toHaveCount(0);
      await expect(main.getByRole('table')).toHaveCount(0);
      await expect(main.getByRole('button')).toHaveCount(0);
      await expect(main.getByRole('textbox')).toHaveCount(0);
      // The shell is the read-only one.
      await expect(page.getByTestId('role-badge')).toContainText('Read-only');
      await expect(mainNav(page).getByRole('link')).toHaveText([
        ...READ_ONLY_NAV_LABELS,
      ]);
    }
    // Each page had every chance to ask; none did.
    await page.waitForLoadState('networkidle');
    expect(
      requests.map((request) => `${request.method()} ${request.url()}`),
    ).toEqual([]);
  });
});

test.describe('what the server refuses a read-only session', () => {
  test('every console-user route is 403 not_authorized, and nothing changed', async () => {
    const user = theReader();
    const session = await readerApi();
    const headers = mutationHeaders(session);
    const before = await listUsers(admin, url);
    const intruder = uniqueName('ro-intruder');
    const entry = freshPassphrase();

    const attempts = [
      await session.api.get(url(USERS)),
      await session.api.get(url(`${USERS}?page=1&page_size=5`)),
      await session.api.post(url(USERS), {
        headers,
        data: { username: intruder, password: entry, role: 'admin' },
      }),
      await session.api.patch(url(`${USERS}/${user.username}`), {
        headers,
        data: { role: 'admin' },
      }),
      await session.api.post(
        url(`${USERS}/${user.username}/reset-password`),
        { headers, data: { password: entry } },
      ),
      await session.api.post(url(`${USERS}/${admin.identity.username}/disable`), {
        headers,
        data: {},
      }),
      await session.api.post(url(`${USERS}/${user.username}/enable`), {
        headers,
        data: {},
      }),
    ];
    for (const response of attempts) {
      expect(await expectApiError(response, 403, 'not_authorized')).toBe(
        'permission denied',
      );
    }

    // The refusals refused: same users, same roles, same states.
    const after = await listUsers(admin, url);
    const view = (users: typeof after) =>
      users.map(({ username, role, status }) => ({ username, role, status }));
    expect(view(after)).toEqual(view(before));
    expect(after.some((entryUser) => entryUser.username === intruder)).toBe(
      false,
    );
    // The role did not change either, and the session is still read-only.
    const me = (await (await session.api.get(url(AUTH_ME))).json()) as {
      role: string;
      permissions: string[];
    };
    expect(me.role).toBe('read-only');
    expect(me.permissions).toEqual(READ_ONLY_PERMISSIONS);
  });

  test('the audit log is 403 not_authorized, with or without filters', async () => {
    const session = await readerApi();
    for (const query of ['', '?page=1&page_size=10', '?action=login.success']) {
      expect(
        await expectApiError(
          await session.api.get(url(`${AUDIT}${query}`)),
          403,
          'not_authorized',
        ),
      ).toBe('permission denied');
    }
  });

  test('every identity route is 403 not_authorized, and so are the visitors of a link', async () => {
    const session = await readerApi();
    expect(IDENTITY_ROUTES).toHaveLength(15);
    for (const path of [
      ...IDENTITY_ROUTES,
      // With parameters the routes declare: still the role's refusal.
      `${API}/visitor-profiles?risk_level=high&page=2&page_size=10`,
      `${API}/fingerprints?provider=thumbmark&sort_by=confidence&sort_direction=desc`,
      `${API}/ips/${SOME_ID}/visitors?page=1&page_size=25`,
      // A visitor traversal by another door.
      `${API}/analytics/links/${ACTIVE_SLUG}/visitors`,
    ]) {
      const response = await session.api.get(url(path));
      expect(await expectApiError(response, 403, 'not_authorized'), path).toBe(
        'permission denied',
      );
      // The refusal carries nothing but itself.
      expect(JSON.stringify(await response.json())).not.toMatch(
        /_hash|[0-9a-f]{64}/i,
      );
    }
    // The same routes are served to an admin (so the 403 is the role):
    // empty lists, since nothing collects identity data yet.
    for (const [, path] of IDENTITY_COLLECTIONS) {
      const served = await admin.api.get(url(path));
      expect(served.status(), path).toBe(200);
      expect(await served.json()).toEqual({
        items: [],
        total: 0,
        page: 1,
        page_size: 50,
      });
    }
    // The aggregate counts stay readable: that is what the role keeps.
    const overview = await session.api.get(url(`${API}/analytics/overview`));
    expect(overview.status()).toBe(200);
    const totals = (
      (await overview.json()) as { totals: Record<string, number> }
    ).totals;
    for (const key of [
      'unique_visitor_profiles',
      'unique_fingerprints',
      'unique_ips',
    ]) {
      expect(typeof totals[key], key).toBe('number');
    }
  });

  test('a URL-pair change is 403 not_authorized and the link is untouched', async () => {
    const session = await readerApi();
    const link = url(`${API}/url-pairs/${ACTIVE_SLUG}`);
    const before = (await (await admin.api.get(link)).json()) as object;
    for (const body of [{ enabled: false }, { tags: ['taken-over'] }]) {
      expect(
        await expectApiError(
          await session.api.patch(link, {
            headers: mutationHeaders(session),
            data: body,
          }),
          403,
          'not_authorized',
        ),
      ).toBe('permission denied');
    }
    expect((await (await admin.api.get(link)).json()) as object).toEqual(
      before,
    );
  });

  for (const list of ['url-pairs', 'analytics/links']) {
    test(`${list}: status=all and status=deleted are refused, the other views are served`, async () => {
      const session = await readerApi();
      for (const status of ['all', 'deleted']) {
        expect(
          await expectApiError(
            await session.api.get(url(`${API}/${list}?status=${status}`)),
            403,
            'not_authorized',
          ),
        ).toBe('permission denied');
      }
      // The same views are served to an admin (so the 403 is the role).
      for (const status of ['all', 'deleted']) {
        expect(
          (await admin.api.get(url(`${API}/${list}?status=${status}`))).status(),
        ).toBe(200);
      }
      for (const query of ['', '?status=active', '?status=disabled', '?status=expired']) {
        const served = await session.api.get(url(`${API}/${list}${query}`));
        expect(served.status(), `${list}${query}`).toBe(200);
        const body = (await served.json()) as { items: { status: string }[] };
        // No deleted link reaches the role through a list.
        expect(body.items.map((item) => item.status)).not.toContain('deleted');
      }
    });
  }
});

test.describe('the link pages for a read-only user', () => {
  for (const [route, tableName, listPath] of [
    ['url-pairs', 'URL pairs', `${API}/url-pairs`],
    ['analytics/links', 'Link analytics', `${API}/analytics/links`],
  ] as const) {
    test(`${tableName}: no all/deleted view is offered or requested, and no change control`, async ({
      page,
      context,
      browser,
    }) => {
      await actAsReader(context, browser);
      const requests = recordApiRequests(page);
      // The page watcher fails the test on any 403: passing proves that
      // the refused views were never asked for.
      for (const refused of ['deleted', 'all']) {
        await page.goto(
          url(`/admin/${route}?status=${refused}&q=${ACTIVE_SLUG}`),
        );
        const table = page.getByRole('table', { name: tableName });
        // The default view (active links) - not an error state.
        await expect(
          table.getByRole('link', { name: ACTIVE_SLUG, exact: true }),
        ).toBeVisible();
        await expect(page.getByRole('alert')).toHaveCount(0);
        const status = page.getByRole('combobox', { name: 'Status' });
        await expect(status).toHaveValue('');
        expect(
          await status
            .locator('option')
            .evaluateAll((options) =>
              options.map((option) => (option as HTMLOptionElement).value),
            ),
        ).toEqual(['', 'disabled', 'expired']);
        // The address no longer claims a view that is not shown; the rest
        // of it is kept.
        await expect
          .poll(() => new URL(page.url()).searchParams.get('status'))
          .toBeNull();
        expect(new URL(page.url()).searchParams.get('q')).toBe(ACTIVE_SLUG);
        // No change control for this role.
        await expect(
          page.getByRole('button', { name: /^(Disable|Enable|Edit)/ }),
        ).toHaveCount(0);
      }
      // A view the role may have is requested as chosen.
      await page.getByRole('combobox', { name: 'Status' }).selectOption('disabled');
      await expect
        .poll(() => new URL(page.url()).searchParams.get('status'))
        .toBe('disabled');
      await expect
        .poll(() =>
          requests
            .map((request) => new URL(request.url()))
            .filter((sent) => sent.pathname === listPath)
            .at(-1)
            ?.searchParams.get('status'),
        )
        .toBe('disabled');

      const lists = requests
        .map((request) => new URL(request.url()))
        .filter((sent) => sent.pathname === listPath);
      expect(lists.length).toBeGreaterThan(0);
      for (const sent of lists) {
        expect(['disabled', null]).toContain(sent.searchParams.get('status'));
      }
      expect(requests.every((request) => request.method() === 'GET')).toBe(
        true,
      );
    });
  }

  test('link detail: readable, with no edit, enable or disable control and no request but reads', async ({
    page,
    context,
    browser,
  }) => {
    await actAsReader(context, browser);
    const requests = recordApiRequests(page);
    const log = watchLeaks(page);
    for (const route of ['url-pairs', 'analytics/links']) {
      await page.goto(url(`/admin/${route}/${ACTIVE_SLUG}`));
      await expect(
        page.getByRole('heading', { level: 1, name: `Link ${ACTIVE_SLUG}` }),
      ).toBeVisible();
      const card = page.getByRole('region', { name: 'Link', exact: true });
      await expect(card).toContainText(ACTIVE_LINKS[0]?.url ?? '');
      await expect(page.getByRole('region', { name: 'Redirect timeline' })).toBeVisible();
      await expect(
        page.getByRole('button', {
          name: /^(Edit|Disable|Enable|Save|Restore|Delete)/,
        }),
      ).toHaveCount(0);
      await expect(page.getByRole('form', { name: /Edit link/ })).toHaveCount(0);
      await expect(page.getByRole('alert')).toHaveCount(0);
      // The read-only actions remain.
      await expect(
        card.getByRole('button', { name: 'Copy short code' }),
      ).toBeVisible();
    }
    expect(requests.length).toBeGreaterThan(0);
    expect(requests.every((request) => request.method() === 'GET')).toBe(true);
    await expectNoHashAnywhere(page, log);
  });

  test('a soft-deleted link is still readable by its address, read-only', async ({
    page,
    context,
    browser,
  }) => {
    await actAsReader(context, browser);
    const requests = recordApiRequests(page);
    await page.goto(url(`/admin/url-pairs/${GONE_SLUG}`));
    await expect(
      page.getByRole('heading', { level: 1, name: `Link ${GONE_SLUG}` }),
    ).toBeVisible();
    const card = page.getByRole('region', { name: 'Link', exact: true });
    await expect(card).toContainText('deleted');
    await expect(card).toContainText(DELETED_LINK.url);
    await expect(
      page.getByRole('button', {
        name: /^(Edit|Disable|Enable|Save|Restore|Delete)/,
      }),
    ).toHaveCount(0);
    expect(requests.every((request) => request.method() === 'GET')).toBe(true);
  });
});

test.describe('a console that believes it is an admin', () => {
  /**
   * The permission list is a hint. Here the hint lies: the identity the
   * console is TOLD (login / `auth/me`) is rewritten on its way in to
   * carry the admin hints, while the session the SERVER sees stays the
   * real read-only one. The Admin-only pages therefore mount and ask -
   * and the real router answers `403 not_authorized`. Nothing but the
   * hint is mocked; the refusal and what the console does with it are
   * real.
   */
  async function believeAdmin(page: Page): Promise<void> {
    await page.route(`**${API}/auth/**`, async (route) => {
      const response = await route.fetch();
      let body: unknown;
      try {
        body = await response.json();
      } catch {
        await route.fulfill({ response });
        return;
      }
      const identity = body as { permissions?: string[] };
      if (!Array.isArray(identity.permissions)) {
        await route.fulfill({ response });
        return;
      }
      await route.fulfill({
        response,
        json: {
          ...identity,
          permissions: [
            ...identity.permissions,
            'console_users:manage',
            'audit_log:read',
          ],
        },
      });
    });
  }

  for (const [path, heading, api, area] of [
    ['/admin/audit-log', 'Audit Log', AUDIT, 'the audit log'],
    ['/admin/console-users', 'Console Users', USERS, 'console user management'],
    [
      '/admin/visitor-profiles',
      'Visitor Profiles',
      `${API}/visitor-profiles`,
      'the identity explorer',
    ],
    [
      '/admin/fingerprints?provider=thumbmark',
      'Fingerprints',
      `${API}/fingerprints`,
      'the identity explorer',
    ],
    ['/admin/ips', 'IP Addresses', `${API}/ips`, 'the identity explorer'],
    [
      `/admin/visitor-profiles/${SOME_ID}`,
      `Visitor profile ${SOME_ID.slice(0, 8)}…`,
      `${API}/visitor-profiles/${SOME_ID}`,
      'the identity explorer',
    ],
    [
      `/admin/ips/${SOME_ID}?open=events`,
      `IP network ${SOME_ID.slice(0, 8)}…`,
      `${API}/ips/${SOME_ID}`,
      'the identity explorer',
    ],
  ] as const) {
    test(`${heading}: the server's 403 leads to "Not permitted" with nothing shown`, async ({
      page,
      context,
      browser,
      problems,
    }) => {
      await actAsReader(context, browser);
      await believeAdmin(page);
      const requests = recordApiRequests(page);
      const log = watchLeaks(page);
      problems.expectFailure(403, 'GET', api);

      const refused = page.waitForResponse(
        (response) => new URL(response.url()).pathname === api,
      );
      await page.goto(url(path));
      const answer = await refused;
      expect(answer.status()).toBe(403);
      expect(
        ((await answer.json()) as { error: { code: string } }).error.code,
      ).toBe('not_authorized');

      const alert = page.getByRole('main').getByRole('alert');
      await expect(alert).toContainText('Not permitted');
      await expect(alert).toContainText(
        `your account does not have admin access to ${area}`,
      );
      // The page body is gone: no heading, no table, no row.
      await expect(
        page.getByRole('heading', { level: 1, name: heading }),
      ).toHaveCount(0);
      await expect(page.getByRole('table')).toHaveCount(0);

      // "Check again" asks again - and is refused again.
      const again = page.waitForResponse(
        (response) => new URL(response.url()).pathname === api,
      );
      await alert.getByRole('button', { name: 'Check again' }).click();
      expect((await again).status()).toBe(403);
      await expect(alert).toContainText('Not permitted');

      // Only that read was sent; no mutation was attempted.
      expect(
        [...new Set(requests.map((request) => `${request.method()} ${new URL(request.url()).pathname}`))],
      ).toEqual([`GET ${api}`]);
      await expectNoHashAnywhere(page, log);
      // The console re-reads the session after a refusal; such a read may
      // still be on its way through the rewriting route when the test
      // ends. Let go of it without failing on the closing page.
      await page.unrouteAll({ behavior: 'ignoreErrors' });
    });
  }
});

test('the refusals are on record: the admin finds them in the audit log', async () => {
  const user = theReader();
  const response = await admin.api.get(
    url(`${AUDIT}?user=${user.username}&page_size=500`),
  );
  expect(response.status()).toBe(200);
  const body = (await response.json()) as {
    items: {
      console_user: string;
      action: string;
      result: string;
      fields: string[];
      target_type?: string;
      target_id?: string;
      source_present: boolean;
    }[];
  };
  expect(body.items.every((row) => row.console_user === user.username)).toBe(
    true,
  );
  const seen = (action: string, result: string) =>
    body.items.filter((row) => row.action === action && row.result === result);

  expect(seen('login.success', 'success').length).toBeGreaterThan(0);
  // One bounded row for the refused audit reads of each session.
  expect(seen('audit.read', 'not_authorized').length).toBeGreaterThan(0);
  // Each refused change, with the NAMES of what was sent and no target.
  for (const [action, fields] of [
    ['user.create', ['password', 'role']],
    ['user.set_role', ['role']],
    ['user.reset_password', ['password']],
    ['user.disable', []],
    ['user.enable', []],
    ['link.update', ['enabled']],
    ['link.update', ['tags']],
  ] as const) {
    const rows = seen(action, 'not_authorized').filter(
      (row) => JSON.stringify(row.fields) === JSON.stringify(fields),
    );
    expect(rows.length, `${action} ${fields.join(',')}`).toBeGreaterThan(0);
    for (const row of rows) {
      expect(row.target_id).toBeUndefined();
    }
  }
  // Each refused identity read: one row per session and command, with
  // the surrogate id it addressed (never a filter, a sort or a page), a
  // recorded peer and no argument name at all.
  for (const [kind] of IDENTITY_COLLECTIONS) {
    for (const verb of ['list', 'get', 'related']) {
      const rows = seen(`${kind}.${verb}`, 'not_authorized');
      expect(rows.length, `${kind}.${verb}`).toBeGreaterThan(0);
      for (const row of rows) {
        expect(row.fields).toEqual([]);
        expect(row.target_type).toBe(kind);
        expect(row.source_present).toBe(true);
        expect(row.target_id).toBe(verb === 'list' ? undefined : SOME_ID);
      }
    }
  }
  // Bounded: far fewer rows than refused requests (the role was refused
  // on each of the fifteen routes several times over).
  expect(
    body.items.filter((row) => /^(visitor|fingerprint|ip)\./.test(row.action))
      .length,
  ).toBeLessThanOrEqual(9 * 4);
  // No value anywhere: not the user's password, not the one it tried to
  // set, not a filter value that was sent, and no digest.
  const text = JSON.stringify(body);
  expect(text).not.toContain(user.passphrase);
  for (const value of ['thumbmark', 'confidence', 'source_ip']) {
    expect(text, `the audit rows repeat "${value}"`).not.toContain(value);
  }
  expect(text).not.toMatch(/_hash|[0-9a-f]{64}/i);
});
