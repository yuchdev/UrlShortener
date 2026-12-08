import { API, throttleUrl, backend, SKIP_DESCRIPTION } from './env';
import {
  expect,
  LOGIN_ERROR_THROTTLED,
  SESSION_COOKIE,
  SKIP_SUITE,
  submitLogin,
  test,
} from './fixtures';

/**
 * Login throttling end to end (ADR 0004 §2): once the per-peer attempt
 * budget is spent the listener answers `429 rate_limited` without checking
 * credentials, and the login form says so.
 *
 * It deliberately exhausts the throttle, after which nobody can sign in
 * for the rest of the window - so it has a backend of its own
 * (`throttleUrl`, a budget of a few attempts) and locks nobody else out.
 * The `zz-` prefix still keeps it at the end of the run.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

test('throttled logins get 429 rate_limited and the form says so', async ({
  page,
  context,
  request,
}) => {
  test.setTimeout(120_000);
  const { username, passphrase, loginRateLimit } = backend();
  const wrong = ['not', 'the', 'right', 'one'].join('-');

  // Spend what is left of the budget with rejected attempts.
  let throttled = false;
  for (let attempt = 0; attempt < loginRateLimit + 5; attempt += 1) {
    const response = await request.post(throttleUrl(`${API}/auth/login`), {
      headers: { 'Content-Type': 'application/json' },
      data: { username: 'throttle-target', password: wrong },
    });
    if (response.status() === 429) {
      const body = (await response.json()) as {
        error: { code: string; message: string; request_id: string };
      };
      expect(body.error.code).toBe('rate_limited');
      expect(body.error.request_id).not.toBe('');
      throttled = true;
      break;
    }
    expect(response.status()).toBe(401);
  }
  expect(throttled, 'the listener throttled within the budget').toBe(true);

  // Even the correct credentials are now refused, with the throttle message.
  await page.goto(throttleUrl('/admin/login'));
  const answer = page.waitForResponse(
    (response) => new URL(response.url()).pathname === `${API}/auth/login`,
  );
  await submitLogin(page, username, passphrase);

  expect((await answer).status()).toBe(429);
  await expect(page.getByRole('alert')).toHaveText(LOGIN_ERROR_THROTTLED);
  await expect(page).toHaveURL(throttleUrl('/admin/login'));
  expect(
    (await context.cookies()).filter(({ name }) => name === SESSION_COOKIE),
  ).toEqual([]);
});
