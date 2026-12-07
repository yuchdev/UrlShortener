import { randomBytes } from 'node:crypto';

import type { Page, Request } from '@playwright/test';

import { API, appUrl, backend, SKIP_DESCRIPTION } from './env';
import { expect, signInAsAdmin, SKIP_SUITE, test } from './fixtures';
import { expectNoHashAnywhere, watchLeaks } from './leaks';
import { recordApiRequests } from './users';

/**
 * The identity explorer in a real browser against the real backend (Task
 * 05.0/05; the spec's `e2e_35_admin_identity_explorer`), on a backend that
 * holds NO identity data: tracking is not enabled there, so every identity
 * list is empty and every record is `404`. Covered here, for real:
 *
 *  - the three list pages: the first (and only) request of each, exactly
 *    the declared parameters, and an empty state that does not claim a
 *    cause;
 *  - filters and sorting as URL state; values outside the enumerations
 *    are dropped by the console and never reach the server;
 *  - an address that is not a surrogate id is refused by the console
 *    before any request, and is not echoed;
 *  - a well-formed id nobody has: one request, `404`, the not-found state;
 *  - nothing is requested on hover or focus;
 *  - no identity value in web storage; logout empties what was loaded;
 *  - the reads are on record in the audit log, without values;
 *  - no `*_hash` key and no digest-shaped value anywhere.
 *
 * POPULATED lists and records (rows, cross-links, risk, signals, related
 * sections and their audit rows) are covered against a backend with
 * tracking enabled and real data in `identity-populated.spec.ts` (Task
 * 06.0/05). The related-section tests that used to live here, on a
 * synthetic record served in place of the real answer, moved there and
 * now run on real records.
 *
 * Runs on the first backend; reads only.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const url = appUrl;

interface Kind {
  /** Audit name of the kind. */
  name: 'visitor' | 'fingerprint' | 'ip';
  /** Navigation label and page heading. */
  nav: string;
  /** Console route of the list. */
  route: string;
  /** API path of the list. */
  api: string;
  /** Plural used by the empty state. */
  plural: string;
  /** Lower-case noun of one record. */
  noun: string;
  /** Title of one record. */
  title: string;
  /** Text of the link back to the list. */
  back: string;
}

const KINDS: readonly Kind[] = [
  {
    name: 'visitor',
    nav: 'Visitor Profiles',
    route: '/admin/visitor-profiles',
    api: `${API}/visitor-profiles`,
    plural: 'visitor profiles',
    noun: 'visitor profile',
    title: 'Visitor profile',
    back: 'All visitor profiles',
  },
  {
    name: 'fingerprint',
    nav: 'Fingerprints',
    route: '/admin/fingerprints',
    api: `${API}/fingerprints`,
    plural: 'fingerprints',
    noun: 'fingerprint',
    title: 'Fingerprint',
    back: 'All fingerprints',
  },
  {
    name: 'ip',
    nav: 'IP Addresses',
    route: '/admin/ips',
    api: `${API}/ips`,
    plural: 'IP networks',
    noun: 'IP network',
    title: 'IP network',
    back: 'All IP networks',
  },
];

const EMPTY_DESCRIPTION =
  'No identity data has been collected yet, or none is retained any more. ' +
  'Records appear here once visitor tracking writes them.';
const EMPTY_FILTERED_DESCRIPTION =
  'Nothing matches the selected filters - or no identity data has been ' +
  'collected yet.';
/** A random, well-formed surrogate id: nobody has it, nobody else reads it. */
function randomId(): string {
  return randomBytes(16).toString('hex');
}

function mainNav(page: Page) {
  return page.getByRole('navigation', { name: 'Main navigation' });
}

/** The identity requests among the recorded ones, as `path?query`. */
function identityRequests(requests: readonly Request[]): string[] {
  return requests
    .map((request) => new URL(request.url()))
    .filter(({ pathname }) => KINDS.some(({ api }) => pathname.startsWith(api)))
    .map(({ pathname, search }) => `${pathname}${search}`);
}

/** The query of the newest request to a path. */
function lastQuery(
  requests: readonly Request[],
  path: string,
): Record<string, string> | undefined {
  const sent = requests
    .map((request) => new URL(request.url()))
    .filter(({ pathname }) => pathname === path)
    .at(-1);
  return sent === undefined ? undefined : Object.fromEntries(sent.searchParams);
}

/** What the page keeps outside memory. */
function storedState(page: Page): Promise<{ storage: number; cookie: string }> {
  return page.evaluate(() => ({
    storage: window.localStorage.length + window.sessionStorage.length,
    cookie: document.cookie,
  }));
}

test.describe('identity explorer: the lists', () => {
  test('each list opens from the navigation with one request and an honest empty state', async ({
    page,
  }) => {
    await signInAsAdmin(page);
    const requests = recordApiRequests(page);
    const log = watchLeaks(page);

    for (const kind of KINDS) {
      const before = identityRequests(requests).length;
      await mainNav(page).getByRole('link', { name: kind.nav }).click();
      await expect(page).toHaveURL(url(kind.route));
      const main = page.getByRole('main');
      await expect(
        main.getByRole('heading', { level: 1, name: kind.nav }),
      ).toBeVisible();
      await expect(
        main.getByText('Administrators only; every read of identity data is'),
      ).toBeVisible();
      // Empty - and the page does not pretend to know why.
      await expect(main.getByText(`No ${kind.plural} to show`)).toBeVisible();
      await expect(main.getByText(EMPTY_DESCRIPTION)).toBeVisible();
      await expect(main.getByRole('alert')).toHaveCount(0);
      // No free-text search over identity data, anywhere on the page.
      await expect(main.getByRole('textbox')).toHaveCount(0);
      await expect(main.getByRole('searchbox')).toHaveCount(0);

      // One request, with the declared parameters and the default order.
      await page.waitForLoadState('networkidle');
      expect(identityRequests(requests).slice(before)).toHaveLength(1);
      expect(lastQuery(requests, kind.api)).toEqual({
        page: '1',
        page_size: '50',
        sort_by: 'last_seen_at',
        sort_direction: 'desc',
      });
    }
    expect(requests.every((request) => request.method() === 'GET')).toBe(true);
    // Nothing of it outside memory, and no digest anywhere.
    expect(await storedState(page)).toEqual({ storage: 0, cookie: '' });
    await expectNoHashAnywhere(page, log);
  });

  test('"Refresh" asks again, once; hovering and focusing ask for nothing', async ({
    page,
  }) => {
    await signInAsAdmin(page);
    const requests = recordApiRequests(page);

    // On the dashboard: pointing at the explorer's links loads nothing.
    for (const kind of KINDS) {
      const link = mainNav(page).getByRole('link', { name: kind.nav });
      await link.hover();
      await link.focus();
    }
    await page.waitForLoadState('networkidle');
    expect(identityRequests(requests)).toEqual([]);

    const [visitors] = KINDS;
    if (visitors === undefined) {
      throw new Error('no kinds');
    }
    await page.goto(url(visitors.route));
    await expect(
      page.getByText(`No ${visitors.plural} to show`),
    ).toBeVisible();
    await page.waitForLoadState('networkidle');
    expect(identityRequests(requests)).toHaveLength(1);

    // Pointing at the other lists, at the filter and at Refresh: nothing.
    for (const kind of KINDS) {
      await mainNav(page).getByRole('link', { name: kind.nav }).hover();
    }
    const refresh = page.getByRole('button', { name: 'Refresh' });
    await refresh.hover();
    await refresh.focus();
    const risk = page
      .getByRole('search', { name: 'Visitor profiles filters' })
      .getByLabel('Risk level');
    await risk.hover();
    await risk.focus();
    await page.waitForLoadState('networkidle');
    expect(identityRequests(requests)).toHaveLength(1);

    // Asking is an explicit step.
    await refresh.click();
    await expect(page.getByRole('status').filter({ hasText: 'refreshed' })).toHaveText(
      'Visitor profiles refreshed.',
    );
    expect(identityRequests(requests)).toHaveLength(2);
    expect(identityRequests(requests).every((sent) => sent.startsWith(visitors.api))).toBe(
      true,
    );
  });

  test('filters and sorting are URL state, sent under their wire names and nothing else', async ({
    page,
  }) => {
    await signInAsAdmin(page);
    const requests = recordApiRequests(page);
    const api = `${API}/fingerprints`;
    await page.goto(url('/admin/fingerprints'));
    await expect(page.getByText('No fingerprints to show')).toBeVisible();

    // The filters are fixed lists.
    const filters = page.getByRole('search', { name: 'Fingerprints filters' });
    const options = (label: string): Promise<string[]> =>
      filters
        .getByLabel(label)
        .locator('option')
        .evaluateAll((all) =>
          all.map((option) => (option as HTMLOptionElement).value),
        );
    expect(await options('Provider')).toEqual([
      '',
      'noop',
      'thumbmark',
      'fingerprint_pro',
    ]);
    expect(await options('Risk level')).toEqual([
      '',
      'low',
      'medium',
      'high',
      'critical',
    ]);

    await filters.getByLabel('Provider').selectOption('thumbmark');
    await expect
      .poll(() => new URL(page.url()).searchParams.get('provider'))
      .toBe('thumbmark');
    await expect(page.getByText('No matching fingerprints')).toBeVisible();
    await expect(page.getByText(EMPTY_FILTERED_DESCRIPTION)).toBeVisible();
    await filters.getByLabel('Risk level').selectOption('high');
    await expect
      .poll(() => lastQuery(requests, api))
      .toEqual({
        page: '1',
        page_size: '50',
        sort_by: 'last_seen_at',
        sort_direction: 'desc',
        provider: 'thumbmark',
        risk_level: 'high',
      });
    expect(Object.fromEntries(new URL(page.url()).searchParams)).toEqual({
      provider: 'thumbmark',
      risk_level: 'high',
    });

    // The empty state of a filtered list offers the way back.
    await page
      .getByRole('main')
      .getByRole('button', { name: 'Clear filters' })
      .last()
      .click();
    await expect(page.getByText('No fingerprints to show')).toBeVisible();
    await expect.poll(() => new URL(page.url()).search).toBe('');
    // (The unfiltered page may come from memory: it was read moments ago.)
    await expect(
      page.getByRole('main').getByRole('button', { name: 'Clear filters' }),
    ).toHaveCount(0);

    // A deep link: what is declared is sent as written...
    await page.goto(
      url(
        '/admin/fingerprints?page=3&page_size=25&sort_by=confidence&sort_direction=asc&risk_level=critical&provider=noop',
      ),
    );
    await expect(page.getByText('No matching fingerprints')).toBeVisible();
    await expect
      .poll(() => lastQuery(requests, api))
      .toEqual({
        page: '3',
        page_size: '25',
        sort_by: 'confidence',
        sort_direction: 'asc',
        risk_level: 'critical',
        provider: 'noop',
      });

    // ...and what is not - a provider or level outside the lists, a sort
    // field of another list, a search, a hash filter - never leaves the
    // browser. The page watcher fails the test on any 400.
    for (const [route, path, junk] of [
      [
        '/admin/fingerprints',
        api,
        `provider=acme&risk_level=severe&sort_by=id&sort_direction=asc&q=x&fingerprint_hash=${'a'.repeat(64)}`,
      ],
      [
        '/admin/visitor-profiles',
        `${API}/visitor-profiles`,
        'provider=noop&sort_by=confidence&sort_direction=asc&q=x&visitor_profile_id=abc',
      ],
      [
        '/admin/ips',
        `${API}/ips`,
        'provider=noop&sort_by=ip_coarse&sort_direction=asc&ip=203.0.113.7&from=1&to=2',
      ],
    ] as const) {
      const before = requests.length;
      await page.goto(url(`${route}?${junk}`));
      await expect(page.getByText(/^No .+ to show$/)).toBeVisible();
      await page.waitForLoadState('networkidle');
      const sent = requests
        .slice(before)
        .map((request) => new URL(request.url()))
        .filter(({ pathname }) => pathname === path);
      expect(sent.length).toBeGreaterThan(0);
      for (const request of sent) {
        expect(Object.fromEntries(request.searchParams), route).toEqual({
          page: '1',
          page_size: '50',
          sort_by: 'last_seen_at',
          sort_direction: 'desc',
        });
      }
    }
  });
});

test.describe('identity explorer: a record by its address', () => {
  test('an address that is not a surrogate id is refused by the console: nothing requested, nothing echoed', async ({
    page,
  }) => {
    await signInAsAdmin(page);
    const requests = recordApiRequests(page);
    const BAD = [
      'not-an-id',
      // One short, one long, upper case.
      '0123456789abcdef0123456789abcde',
      '0123456789abcdef0123456789abcdef0',
      '0123456789ABCDEF0123456789ABCDEF',
      // The shape of a stored digest, and an address.
      'c0ffee'.repeat(11).slice(0, 64),
      '203.0.113.7',
    ];
    for (const kind of KINDS) {
      for (const bad of BAD) {
        await page.goto(url(`${kind.route}/${bad}`));
        const main = page.getByRole('main');
        await expect(
          main.getByRole('heading', {
            level: 1,
            name: `Invalid ${kind.noun} address`,
          }),
        ).toBeVisible();
        await expect(
          main.getByText(`This is not a valid ${kind.noun} address`),
        ).toBeVisible();
        await expect(main.getByText('Nothing was requested.')).toBeVisible();
        // Not echoed, and no way to "load it anyway".
        await expect(main).not.toContainText(bad);
        await expect(main.getByRole('button')).toHaveCount(0);
        await expect(
          main.getByRole('link', { name: kind.back }),
        ).toBeVisible();
      }
    }
    await page.waitForLoadState('networkidle');
    expect(
      requests.map((request) => `${request.method()} ${request.url()}`),
    ).toEqual([]);
  });

  test('a well-formed id nobody has: one request, 404, the not-found state', async ({
    page,
    problems,
  }) => {
    await signInAsAdmin(page);
    const requests = recordApiRequests(page);
    const log = watchLeaks(page);
    for (const kind of KINDS) {
      const id = randomId();
      const path = `${kind.api}/${id}`;
      problems.expectFailure(404, 'GET', path);
      const before = requests.length;
      const answered = page.waitForResponse(
        (response) => new URL(response.url()).pathname === path,
      );
      // With sections "open" in the address: without a record there is
      // nothing to hang them on, and none is requested.
      await page.goto(url(`${kind.route}/${id}?open=events`));
      const answer = await answered;
      expect(answer.status()).toBe(404);
      expect(
        ((await answer.json()) as { error: { code: string } }).error.code,
      ).toBe('not_found');

      const main = page.getByRole('main');
      await expect(
        main.getByRole('heading', {
          level: 1,
          name: `${kind.title} ${id.slice(0, 8)}…`,
        }),
      ).toBeVisible();
      await expect(main.getByText(`${kind.title} not found`)).toBeVisible();
      await expect(
        main.getByText(
          `No ${kind.noun} has this ID. It may no longer be retained.`,
        ),
      ).toBeVisible();
      await expect(main.getByRole('alert')).toHaveCount(0);
      await page.waitForLoadState('networkidle');
      // A 404 is not retried, and nothing else was asked.
      expect(
        requests
          .slice(before)
          .map((request) => `${request.method()} ${new URL(request.url()).pathname}`),
      ).toEqual([`GET ${path}`]);
    }
    await expectNoHashAnywhere(page, log);
  });
});

test.describe('identity explorer: what stays behind', () => {
  test('the reads show up in the Audit Log page, without a value', async ({
    page,
  }) => {
    await signInAsAdmin(page);
    const log = watchLeaks(page);
    // Read with a filter and a sort, so that there is something that
    // must not be recorded.
    await page.goto(
      url(
        '/admin/visitor-profiles?risk_level=critical&sort_by=redirect_count&sort_direction=asc',
      ),
    );
    await expect(page.getByText('No matching visitor profiles')).toBeVisible();

    await page.goto(
      url(
        `/admin/audit-log?user=${backend().username}&action=visitor.list&result=ok`,
      ),
    );
    const table = page.getByRole('table', { name: 'Audit log' });
    await expect(table).toBeVisible();
    const rows = table.locator('tbody tr');
    await expect(rows.first()).toContainText('visitor.list');
    await expect(rows.first()).toContainText(backend().username);
    await expect(rows.first()).toContainText('Network peer recorded');
    const text = (await rows.allTextContents()).join('\n');
    for (const value of ['critical', 'redirect_count', 'risk_level']) {
      expect(text, `the audit rows repeat "${value}"`).not.toContain(value);
    }
    await expectNoHashAnywhere(page, log);
  });

  test('logging out leaves nothing: the explorer needs a session again, and asks for nothing without one', async ({
    page,
  }) => {
    await signInAsAdmin(page);
    for (const kind of KINDS) {
      await page.goto(url(kind.route));
      await expect(
        page.getByText(`No ${kind.plural} to show`),
      ).toBeVisible();
    }
    expect(await storedState(page)).toEqual({ storage: 0, cookie: '' });

    await page.getByRole('button', { name: 'Log out' }).click();
    await expect(page).toHaveURL(url('/admin/login'));
    expect(await storedState(page)).toEqual({ storage: 0, cookie: '' });

    // Back, or by address: the login page, and no identity request.
    const requests = recordApiRequests(page);
    await page.goBack();
    await expect(page).toHaveURL(url('/admin/login'));
    for (const kind of KINDS) {
      await page.goto(url(`${kind.route}/${randomId()}`));
      await expect(page).toHaveURL(url('/admin/login'));
      await expect(page.getByRole('button', { name: 'Sign in' })).toBeVisible();
    }
    await page.waitForLoadState('networkidle');
    expect(identityRequests(requests)).toEqual([]);
  });
});
