import { appUrl, SKIP_DESCRIPTION } from './env';
import { expect, READ_ONLY_NAV_LABELS, SKIP_SUITE, test } from './fixtures';
import {
  createUser,
  recordApiRequests,
  signInAdminApi,
  signInAs,
  type Session,
  type TestUser,
} from './users';

/**
 * Smoke test of the role split (Task 09.0/01): a read-only user signs in,
 * is offered no Console Users entry, and gets a not-authorized state when
 * opening `/admin/console-users` by address.
 *
 * One test, on the first backend, with a read-only user of its own
 * (created over the API as the seeded admin). The role in depth - every
 * refused route, the other Admin-only pages, the link pages, the audit
 * trail of the refusals - is `readonly-permissions.spec.ts`.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const url = appUrl;
let admin: Session | undefined;
let reader: TestUser | undefined;

test.beforeAll(async ({ playwright }) => {
  if (SKIP_SUITE()) {
    return;
  }
  admin = await signInAdminApi(() => playwright.request.newContext(), url);
  reader = await createUser(admin, url, 'smoke-reader', 'read-only');
});

test.afterAll(async () => {
  await admin?.api.dispose();
});

test('smoke: a read-only user has no Console Users entry and cannot open the page', async ({
  page,
}) => {
  if (reader === undefined) {
    throw new Error('the read-only user was not created');
  }
  await signInAs(page, url, reader);
  await expect(page.getByTestId('role-badge')).toContainText('Read-only');

  const nav = page.getByRole('navigation', { name: 'Main navigation' });
  await expect(nav.getByRole('link')).toHaveText([...READ_ONLY_NAV_LABELS]);
  await expect(nav.getByRole('link', { name: 'Console Users' })).toHaveCount(0);

  // By address: a not-authorized state, and the page asks the server nothing.
  const requests = recordApiRequests(page);
  await page.goto(url('/admin/console-users'));
  const main = page.getByRole('main');
  await expect(main.getByText('Not available')).toBeVisible();
  await expect(
    main.getByText('Your role does not include console user management.'),
  ).toBeVisible();
  await expect(main.getByRole('table')).toHaveCount(0);
  await expect(main.getByRole('button')).toHaveCount(0);
  await page.waitForLoadState('networkidle');
  expect(
    requests.map((request) => `${request.method()} ${request.url()}`),
  ).toEqual([]);
});
