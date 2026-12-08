import { API, appUrl, backend, SKIP_DESCRIPTION } from './env';
import {
  ADMIN_NAV_LABELS,
  expect,
  LOGIN_ERROR_INVALID,
  SESSION_COOKIE,
  signInAsAdmin,
  SKIP_SUITE,
  submitLogin,
  test,
} from './fixtures';

/**
 * Browser end-to-end tests of the login flow against the real admin
 * listener (spec 01.0/04 requirement 9, ADR 0004 §1/§2/§4).
 *
 * Only the `admin` role is exercised here. The `read-only` role - created
 * through the console, signed in for real - is the subject of
 * `readonly-permissions.spec.ts` (Task 07.0).
 *
 * Every test also passes through the automatic page watcher of
 * `fixtures.ts`: a CSP violation, console error, uncaught exception or
 * unexpected failed response fails the test.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const HEX_64 = /^[0-9a-f]{64}$/;

test.describe('anonymous visitor', () => {
  test('a visit to /admin/dashboard redirects to /admin/login', async ({
    page,
  }) => {
    await page.goto(appUrl('/admin/dashboard'));

    await expect(page).toHaveURL(appUrl('/admin/login'));
    await expect(page.getByLabel('Username')).toBeVisible();
    await expect(page.getByLabel('Password')).toBeVisible();
    // No shell around the login form.
    await expect(
      page.getByRole('navigation', { name: 'Main navigation' }),
    ).toHaveCount(0);
    await expect(page.getByRole('button', { name: 'Log out' })).toHaveCount(0);
  });

  test('the application root also ends on /admin/login', async ({ page }) => {
    await page.goto(appUrl('/admin/'));

    await expect(page).toHaveURL(appUrl('/admin/login'));
    await expect(page.getByRole('button', { name: 'Sign in' })).toBeVisible();
  });

  test('the login page loads under the strict CSP with a clean console', async ({
    page,
    problems,
  }) => {
    const response = await page.goto(appUrl('/admin/login'));
    await expect(page.getByRole('button', { name: 'Sign in' })).toBeVisible();

    const csp = response?.headers()['content-security-policy'] ?? '';
    expect(csp).toContain("default-src 'self'");
    expect(csp).toContain("script-src 'self'");
    expect(csp).toContain("style-src 'self'");
    expect(csp).not.toContain('unsafe-inline');
    expect(csp).not.toContain('unsafe-eval');

    // The stylesheet really applied (it is an external same-origin file).
    const styleSheets = await page.evaluate(() => document.styleSheets.length);
    expect(styleSheets).toBeGreaterThan(0);

    expect(problems.cspViolations).toEqual([]);
    expect(problems.consoleErrors).toEqual([]);
    expect(problems.pageErrors).toEqual([]);
    expect(problems.failedResponses).toEqual([]);
  });

  test('the CSP is enforced: an injected inline script does not run', async ({
    page,
    problems,
  }) => {
    problems.inspectedByTest = true;
    await page.goto(appUrl('/admin/login'));
    await expect(page.getByRole('button', { name: 'Sign in' })).toBeVisible();

    // Evaluated through the DevTools protocol (not subject to the CSP); the
    // script element it inserts is.
    await page.evaluate(() => {
      const script = document.createElement('script');
      script.textContent = 'document.documentElement.dataset.inlineRan = "1"';
      document.head.appendChild(script);
    });

    await expect
      .poll(() => problems.cspViolations)
      .toContainEqual(expect.stringMatching(/^script-src(-elem)? <- inline$/));
    const ran = await page.evaluate(
      () => document.documentElement.dataset.inlineRan,
    );
    expect(ran).toBeUndefined();
    expect(problems.pageErrors).toEqual([]);
  });

  test('a wrong password shows the generic error and stays on login', async ({
    page,
    context,
  }) => {
    const { username } = backend();
    await page.goto(appUrl('/admin/login'));

    const answer = page.waitForResponse(
      (response) => new URL(response.url()).pathname === `${API}/auth/login`,
    );
    await submitLogin(page, username, ['not', 'the', 'right', 'one'].join('-'));

    expect((await answer).status()).toBe(401);
    const alert = page.getByRole('alert');
    await expect(alert).toHaveText(LOGIN_ERROR_INVALID);
    // The server's own wording is not echoed.
    await expect(alert).not.toContainText('invalid credentials');
    await expect(page).toHaveURL(appUrl('/admin/login'));
    await expect(page.getByLabel('Password')).toHaveValue('');
    expect(
      (await context.cookies()).filter(({ name }) => name === SESSION_COOKIE),
    ).toEqual([]);

    // An unknown user gets the very same message.
    await submitLogin(page, 'nobody', ['some', 'other', 'value'].join('-'));
    await expect(page.getByLabel('Password')).toHaveValue('');
    await expect(page.getByRole('alert')).toHaveText(LOGIN_ERROR_INVALID);
    await expect(page).toHaveURL(appUrl('/admin/login'));
  });
});

test.describe('signed-in admin', () => {
  test('login lands on the dashboard with identity and the full admin nav', async ({
    page,
    problems,
  }) => {
    const { username } = backend();
    await signInAsAdmin(page);

    await expect(page.getByTestId('username')).toContainText(username);
    await expect(page.getByTestId('role-badge')).toContainText('Admin');
    const nav = page.getByRole('navigation', { name: 'Main navigation' });
    await expect(nav.getByRole('link')).toHaveText([...ADMIN_NAV_LABELS]);
    await expect(nav.getByRole('link', { name: 'Console Users' })).toBeVisible();
    await expect(page.getByRole('button', { name: 'Log out' })).toBeEnabled();

    // Dashboard: zero CSP violations, zero console errors.
    expect(problems.cspViolations).toEqual([]);
    expect(problems.consoleErrors).toEqual([]);
    expect(problems.pageErrors).toEqual([]);
    expect(problems.failedResponses).toEqual([]);
  });

  test('a reload keeps the session', async ({ page }) => {
    const { username } = backend();
    await signInAsAdmin(page);

    await page.reload();

    await expect(page).toHaveURL(appUrl('/admin/dashboard'));
    await expect(
      page.getByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeVisible();
    await expect(page.getByTestId('username')).toContainText(username);
    await expect(page.getByTestId('role-badge')).toContainText('Admin');
  });

  test('a signed-in visit to /admin/login goes back to the dashboard', async ({
    page,
  }) => {
    await signInAsAdmin(page);

    await page.goto(appUrl('/admin/login'));

    await expect(page).toHaveURL(appUrl('/admin/dashboard'));
  });

  test('the session cookie is HttpOnly + SameSite=Strict and hidden from scripts', async ({
    page,
    context,
  }) => {
    await signInAsAdmin(page);

    const cookies = await context.cookies();
    expect(cookies.map(({ name }) => name)).toEqual([SESSION_COOKIE]);
    const [session] = cookies;
    expect(session?.httpOnly).toBe(true);
    expect(session?.sameSite).toBe('Strict');
    expect(session?.path).toBe('/admin');
    expect(session?.domain).toBe('127.0.0.1');
    expect(session?.value).toMatch(HEX_64);
    // Plain-HTTP loopback listener: `Secure` would make login impossible
    // (ADR 0004 §2).
    expect(session?.secure).toBe(false);
    // Bounded lifetime (Max-Age = absolute session lifetime), not a
    // browser-session cookie.
    expect(session?.expires).toBeGreaterThan(Date.now() / 1000);

    const visibleToScripts = await page.evaluate(() => document.cookie);
    expect(visibleToScripts).not.toContain(SESSION_COOKIE);
    expect(visibleToScripts).not.toContain(session?.value ?? '');
  });

  test('no auth data reaches localStorage, sessionStorage or the URL', async ({
    page,
    context,
  }) => {
    const { username, passphrase } = backend();
    await page.goto(appUrl('/admin/login'));
    const loginAnswer = page.waitForResponse(
      (response) => new URL(response.url()).pathname === `${API}/auth/login`,
    );
    await submitLogin(page, username, passphrase);
    const identity = (await (await loginAnswer).json()) as {
      csrf_token: string;
    };
    await expect(page).toHaveURL(appUrl('/admin/dashboard'));
    // Exercise a reload and an in-app navigation before looking.
    await page.reload();
    await page
      .getByRole('navigation', { name: 'Main navigation' })
      .getByRole('link', { name: 'Settings' })
      .click();
    await expect(page).toHaveURL(appUrl('/admin/settings'));

    const [session] = (await context.cookies()).filter(
      ({ name }) => name === SESSION_COOKIE,
    );
    expect(session?.value).toMatch(HEX_64);
    expect(identity.csrf_token).toMatch(HEX_64);

    const stored = await page.evaluate(() => {
      const dump = (storage: Storage) =>
        Object.keys(storage).map((key) => `${key}=${storage.getItem(key) ?? ''}`);
      return { local: dump(localStorage), session: dump(sessionStorage) };
    });
    expect(stored.local).toEqual([]);
    const everything = [...stored.local, ...stored.session]
      .join('\n')
      .toLowerCase();
    for (const forbidden of [
      session?.value ?? SESSION_COOKIE,
      identity.csrf_token,
      passphrase.toLowerCase(),
      username,
      'csrf',
      'permissions',
      'console_users:manage',
      SESSION_COOKIE,
    ]) {
      expect(everything).not.toContain(forbidden.toLowerCase());
    }

    expect(page.url()).not.toContain('?');
    expect(page.url()).not.toContain('#');
  });

  test('a deep link to /admin/settings works after login (SPA fallback)', async ({
    page,
  }) => {
    await signInAsAdmin(page);

    const response = await page.goto(appUrl('/admin/settings'));

    // The server answers the unknown file path with index.html.
    expect(response?.status()).toBe(200);
    expect(response?.headers()['content-type']).toContain('text/html');
    expect(response?.headers()['cache-control']).toBe('no-cache');
    await expect(page).toHaveURL(appUrl('/admin/settings'));
    await expect(
      page.getByRole('heading', { level: 1, name: 'Settings' }),
    ).toBeVisible();
    await expect(page.getByTestId('role-badge')).toContainText('Admin');

    await page.reload();
    await expect(page).toHaveURL(appUrl('/admin/settings'));
    await expect(
      page.getByRole('heading', { level: 1, name: 'Settings' }),
    ).toBeVisible();
  });

  test('a deep link visited anonymously is guarded by the login page', async ({
    page,
  }) => {
    await page.goto(appUrl('/admin/settings'));

    await expect(page).toHaveURL(appUrl('/admin/login'));
  });

  test('logout returns to login and ends the session', async ({
    page,
    context,
    request,
  }) => {
    await signInAsAdmin(page);
    const [session] = (await context.cookies()).filter(
      ({ name }) => name === SESSION_COOKIE,
    );
    expect(session?.value).toMatch(HEX_64);

    const logoutAnswer = page.waitForResponse(
      (response) => new URL(response.url()).pathname === `${API}/auth/logout`,
    );
    await page.getByRole('button', { name: 'Log out' }).click();

    const logout = await logoutAnswer;
    expect(logout.status()).toBe(204);
    expect(await logout.request().headerValue('x-csrf-token')).toMatch(HEX_64);
    await expect(page).toHaveURL(appUrl('/admin/login'));
    await expect(page.getByLabel('Username')).toBeVisible();
    expect(
      (await context.cookies()).filter(({ name }) => name === SESSION_COOKIE),
    ).toEqual([]);

    // A direct visit to a protected page is redirected again.
    await page.goto(appUrl('/admin/dashboard'));
    await expect(page).toHaveURL(appUrl('/admin/login'));
    await expect(page.getByLabel('Username')).toBeVisible();

    // The session was revoked server-side, not merely forgotten by the
    // browser: replaying the old cookie is refused.
    const replay = await request.get(appUrl(`${API}/auth/me`), {
      headers: { Cookie: `${SESSION_COOKIE}=${session?.value ?? ''}` },
    });
    expect(replay.status()).toBe(401);
  });
});
