import type { BrowserContext, Locator, Page } from '@playwright/test';

import { API, appUrl, backend, SKIP_DESCRIPTION } from './env';
import { expect, signInAsAdmin, SKIP_SUITE, test } from './fixtures';
import {
  ACTIVE_COUNT,
  ACTIVE_SLUGS,
  activeSlugs,
  ALL_LINKS,
  ALPHA_HOST,
  DISABLED_LINK,
  TOUCHED_SLUG,
} from './seed';

/**
 * The URL Pairs page in a real browser against the REAL backend: the list
 * is served by `GET /admin/api/v1/url-pairs` from links seeded by the
 * global setup (see `seed.ts`).
 *
 * That route refuses any undeclared or repeated query parameter with
 * `400 invalid_request`, and the suite's page watcher (`fixtures.ts`) fails
 * a test on any response >= 400, console error or CSP violation. Every test
 * here therefore also proves "nothing undeclared was sent" by passing; the
 * tests that are about the wire additionally assert the exact parameters.
 *
 * One UI login (the first test); the others reuse a session cookie obtained
 * once over HTTP, to spare the shared login throttle.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const LIST = `${API}/url-pairs`;
const PAGE_PATH = '/admin/url-pairs';

/** What the page sends when nothing is selected. */
const DEFAULT_QUERY = {
  page: '1',
  page_size: '50',
  sort_by: 'created_at',
  sort_direction: 'desc',
};

/** Every parameter the page may ever send to the list route. */
const DECLARED = [
  'page',
  'page_size',
  'sort_by',
  'sort_direction',
  'q',
  'status',
  'tag',
  'campaign',
];

const ASCENDING = [...ACTIVE_SLUGS];
const DESCENDING = [...ACTIVE_SLUGS].reverse();
const SLUG_ASC = 'sort_by=slug&sort_direction=asc';

type Cookies = Awaited<ReturnType<BrowserContext['cookies']>>;
let sessionCookies: Cookies = [];

test.beforeAll(async ({ browser }) => {
  if (SKIP_SUITE()) {
    return;
  }
  const { username, passphrase } = backend();
  const context = await browser.newContext();
  try {
    const login = await context.request.post(appUrl(`${API}/auth/login`), {
      headers: { 'Content-Type': 'application/json' },
      data: { username, password: passphrase },
    });
    expect(login.status()).toBe(200);
    sessionCookies = await context.cookies();
  } finally {
    await context.close();
  }
});

/** Undeclared or repeated parameters seen on list requests of one test. */
let wireViolations: string[] = [];

test.beforeEach(() => {
  wireViolations = [];
});

test.afterEach(() => {
  expect(wireViolations, 'parameters the list route does not declare').toEqual(
    [],
  );
});

/** Query strings of the list requests a page made, oldest first. */
function recordListRequests(page: Page): Record<string, string>[] {
  const seen: Record<string, string>[] = [];
  page.on('request', (request) => {
    const url = new URL(request.url());
    if (url.pathname !== LIST) {
      return;
    }
    const names = [...url.searchParams.keys()];
    // The route refuses repeats and undeclared names; report them with a
    // clearer message than the 400 would give (checked after each test).
    if (new Set(names).size !== names.length) {
      wireViolations.push(`repeated parameter in ${url.search}`);
    }
    for (const name of names) {
      if (!DECLARED.includes(name)) {
        wireViolations.push(`undeclared parameter ${name} in ${url.search}`);
      }
    }
    seen.push(Object.fromEntries(url.searchParams));
  });
  return seen;
}

/** Opens the page as the signed-in admin; `search` includes the `?`. */
async function openList(
  page: Page,
  context: BrowserContext,
  search = '',
): Promise<Record<string, string>[]> {
  await context.addCookies(sessionCookies);
  const requests = recordListRequests(page);
  await page.goto(appUrl(`${PAGE_PATH}${search}`));
  await expect(
    page.getByRole('heading', { level: 1, name: 'URL Pairs' }),
  ).toBeVisible();
  return requests;
}

function table(page: Page): Locator {
  return page.getByRole('table', { name: 'URL pairs' });
}

/** The short-code cells, in display order. */
function slugCells(page: Page): Locator {
  return table(page).locator('tbody tr > td:first-child');
}

/** Waits until the table shows exactly these short codes, settled. */
async function expectRows(page: Page, slugs: readonly string[]): Promise<void> {
  await expect(slugCells(page)).toHaveText([...slugs]);
  await expect(table(page)).toHaveAttribute('aria-busy', 'false');
}

/** Waits until the table shows these short codes in any order. */
async function expectRowSet(
  page: Page,
  slugs: readonly string[],
): Promise<void> {
  await expect
    .poll(async () => (await slugCells(page).allTextContents()).sort())
    .toEqual([...slugs].sort());
  await expect(table(page)).toHaveAttribute('aria-busy', 'false');
}

function searchOf(page: Page): Record<string, string> {
  return Object.fromEntries(new URL(page.url()).searchParams);
}

async function expectSearch(
  page: Page,
  expected: Record<string, string>,
): Promise<void> {
  await expect.poll(() => searchOf(page)).toEqual(expected);
}

async function expectLastRequest(
  requests: Record<string, string>[],
  expected: Record<string, string>,
): Promise<void> {
  await expect.poll(() => requests[requests.length - 1]).toEqual(expected);
}

function sortButton(page: Page, header: string): Locator {
  return page
    .getByRole('columnheader', { name: new RegExp(header) })
    .getByRole('button');
}

function pager(page: Page): Locator {
  return page.getByRole('navigation', { name: 'URL pairs pagination' });
}

function searchBox(page: Page): Locator {
  return page.getByRole('searchbox', { name: 'Search URL pairs' });
}

test.describe('URL pairs: list', () => {
  test('a signed-in admin opens URL Pairs from the sidebar and sees the seeded links', async ({
    page,
  }) => {
    await signInAsAdmin(page);
    const requests = recordListRequests(page);

    await page
      .getByRole('navigation', { name: 'Main navigation' })
      .getByRole('link', { name: 'URL Pairs' })
      .click();

    await expect(page).toHaveURL(appUrl(PAGE_PATH));
    await expect(
      page.getByRole('heading', { level: 1, name: 'URL Pairs' }),
    ).toBeVisible();
    // Only active links by default; created_at desc is covered by the
    // contract spec (ties within a second have no promised order).
    await expectRowSet(page, ACTIVE_SLUGS);
    await expect(
      page.getByText(`Showing 1–${String(ACTIVE_COUNT)} of ${String(ACTIVE_COUNT)}`),
    ).toBeVisible();
    await expect(pager(page).getByText('Page 1 of 1')).toBeVisible();
    await expect(
      page.getByRole('columnheader', { name: /Created/ }),
    ).toHaveAttribute('aria-sort', 'descending');

    // A row shows the server's values as text.
    const row = table(page).getByRole('row').filter({ hasText: 'e2e-04' });
    await expect(row).toContainText('https://beta.example.com/landing/04');
    await expect(row).toContainText('active');
    await expect(row).toContainText('Never');
    // The untrusted target is never a link (Task 04.0 added row links to
    // the console's own pages and, for an http(s) short URL, "Open short
    // link"; none of them points at the target).
    await expect(
      row.locator('a[href*="beta.example.com"]'),
    ).toHaveCount(0);

    expect(requests).toEqual([DEFAULT_QUERY]);
  });

  test('status=all shows every lifecycle state to an admin', async ({
    page,
    context,
  }) => {
    const requests = await openList(page, context, `?${SLUG_ASC}`);
    await expectRows(page, ASCENDING);

    await page.getByRole('combobox', { name: 'Status' }).selectOption('all');
    await expectRows(page, ALL_LINKS.map((link) => link.slug).sort());
    await expectSearch(page, {
      status: 'all',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    await expectLastRequest(requests, {
      ...DEFAULT_QUERY,
      sort_by: 'slug',
      sort_direction: 'asc',
      status: 'all',
    });
    for (const link of ALL_LINKS.filter((each) => each.status !== 'active')) {
      await expect(
        table(page).getByRole('row').filter({ hasText: link.slug }),
      ).toContainText(link.status);
    }

    await page
      .getByRole('combobox', { name: 'Status' })
      .selectOption('disabled');
    await expectRows(page, [DISABLED_LINK.slug]);
    await expect(page.getByText('Showing 1–1 of 1')).toBeVisible();
  });
});

test.describe('URL pairs: sorting', () => {
  test('a column sort changes the URL, the request and the row order', async ({
    page,
    context,
  }) => {
    const requests = await openList(page, context);
    await expectRowSet(page, ACTIVE_SLUGS);
    const shortCode = page.getByRole('columnheader', { name: /Short code/ });
    await expect(shortCode).toHaveAttribute('aria-sort', 'none');

    // A new field starts in the list's default direction.
    await sortButton(page, 'Short code').click();
    await expectSearch(page, { sort_by: 'slug', sort_direction: 'desc' });
    await expectRows(page, DESCENDING);
    await expect(shortCode).toHaveAttribute('aria-sort', 'descending');
    await expectLastRequest(requests, {
      ...DEFAULT_QUERY,
      sort_by: 'slug',
      sort_direction: 'desc',
    });

    // The same field again flips the direction.
    await sortButton(page, 'Short code').click();
    await expectSearch(page, { sort_by: 'slug', sort_direction: 'asc' });
    await expectRows(page, ASCENDING);
    await expect(shortCode).toHaveAttribute('aria-sort', 'ascending');
    await expectLastRequest(requests, {
      ...DEFAULT_QUERY,
      sort_by: 'slug',
      sort_direction: 'asc',
    });

    // updated_at desc: the links touched in the later seeding batch first.
    await sortButton(page, 'Updated').click();
    await expectSearch(page, {
      sort_by: 'updated_at',
      sort_direction: 'desc',
    });
    await expectLastRequest(requests, {
      ...DEFAULT_QUERY,
      sort_by: 'updated_at',
      sort_direction: 'desc',
    });
    const recent = [
      ...activeSlugs((link) => link.batch === 2),
      TOUCHED_SLUG,
    ].sort();
    await expect
      .poll(async () =>
        (await slugCells(page).allTextContents())
          .slice(0, recent.length)
          .sort(),
      )
      .toEqual(recent);
    await expect(shortCode).toHaveAttribute('aria-sort', 'none');

    // Back to the default sort: the URL carries no sort keys again. The
    // view is still fresh in the query cache, so nothing is requested.
    await sortButton(page, 'Created').click();
    await expectSearch(page, {});
    await expect(
      page.getByRole('columnheader', { name: /Created/ }),
    ).toHaveAttribute('aria-sort', 'descending');
    const newer = activeSlugs((link) => link.batch === 2);
    await expect
      .poll(async () =>
        (await slugCells(page).allTextContents()).slice(0, newer.length).sort(),
      )
      .toEqual(newer);

    expect(requests.map((query) => query.sort_by)).toEqual([
      'created_at',
      'slug',
      'slug',
      'updated_at',
    ]);
  });
});

test.describe('URL pairs: pagination', () => {
  test('a small page size walks to the last page with the right summary', async ({
    page,
    context,
  }) => {
    const requests = await openList(page, context, `?page_size=5&${SLUG_ASC}`);
    const next = pager(page).getByRole('button', { name: 'Next' });
    const previous = pager(page).getByRole('button', { name: 'Previous' });

    await expectRows(page, ASCENDING.slice(0, 5));
    await expect(page.getByText('Showing 1–5 of 12')).toBeVisible();
    await expect(pager(page).getByText('Page 1 of 3')).toBeVisible();
    await expect(previous).toHaveAttribute('aria-disabled', 'true');
    await expect(
      page.getByRole('combobox', { name: 'Rows per page' }),
    ).toHaveValue('5');

    await next.click();
    await expectRows(page, ASCENDING.slice(5, 10));
    await expect(page.getByText('Showing 6–10 of 12')).toBeVisible();
    await expect(pager(page).getByText('Page 2 of 3')).toBeVisible();
    await expectSearch(page, {
      page: '2',
      page_size: '5',
      sort_by: 'slug',
      sort_direction: 'asc',
    });

    await next.click();
    await expectRows(page, ASCENDING.slice(10));
    await expect(page.getByText('Showing 11–12 of 12')).toBeVisible();
    await expect(pager(page).getByText('Page 3 of 3')).toBeVisible();
    await expect(next).toHaveAttribute('aria-disabled', 'true');
    await expectLastRequest(requests, {
      page: '3',
      page_size: '5',
      sort_by: 'slug',
      sort_direction: 'asc',
    });

    // The control is `aria-disabled` (it stays focusable); activating it
    // anyway changes nothing and sends nothing.
    await next.click({ force: true });
    await expectSearch(page, {
      page: '3',
      page_size: '5',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    await pager(page).getByRole('button', { name: 'First' }).click();
    await expectRows(page, ASCENDING.slice(0, 5));
    await expect(page.getByText('Showing 1–5 of 12')).toBeVisible();
    await pager(page).getByRole('button', { name: 'Last' }).click();
    await expectRows(page, ASCENDING.slice(10));
    await expect(page.getByText('Showing 11–12 of 12')).toBeVisible();
    // One request per distinct page: revisited pages come from the cache.
    expect(requests.map((query) => query.page)).toEqual(['1', '2', '3']);

    // Browser Back returns to the previous page of the list.
    await page.goBack();
    await expectRows(page, ASCENDING.slice(0, 5));

    // Changing the page size returns to page 1.
    await page
      .getByRole('combobox', { name: 'Rows per page' })
      .selectOption('25');
    await expectRows(page, ASCENDING);
    await expect(page.getByText('Showing 1–12 of 12')).toBeVisible();
    await expectSearch(page, {
      page_size: '25',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
  });

  test('a page beyond the end moves to the last page', async ({
    page,
    context,
  }) => {
    const requests = await openList(
      page,
      context,
      `?page=9&page_size=5&${SLUG_ASC}`,
    );
    await expectRows(page, ASCENDING.slice(10));
    await expect(page.getByText('Showing 11–12 of 12')).toBeVisible();
    await expectSearch(page, {
      page: '3',
      page_size: '5',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    expect(requests.map((query) => query.page)).toEqual(['9', '3']);
    await expect(page.getByRole('alert')).toHaveCount(0);
  });
});

test.describe('URL pairs: smoke', () => {
  // Task 09.0/01: the short path through the page - open it, turn a page,
  // open the disable confirmation as an admin. Cancelled, so the seeded
  // links stay as they are; disabling for real is `link-detail.spec.ts`.
  test('smoke: paginate, then open the disable confirmation dialog', async ({
    page,
    context,
  }) => {
    await openList(page, context, `?page_size=5&${SLUG_ASC}`);
    await expectRows(page, ASCENDING.slice(0, 5));
    await pager(page).getByRole('button', { name: 'Next' }).click();
    await expectRows(page, ASCENDING.slice(5, 10));
    await expect(pager(page).getByText('Page 2 of 3')).toBeVisible();

    const slug = ASCENDING[5] ?? '';
    const mutations: string[] = [];
    page.on('request', (request) => {
      if (request.method() !== 'GET') {
        mutations.push(`${request.method()} ${request.url()}`);
      }
    });
    const row = table(page)
      .getByRole('row')
      .filter({ has: page.getByRole('link', { name: slug, exact: true }) });
    await row.getByRole('button', { name: `Disable ${slug}` }).click();
    const dialog = page.getByRole('dialog', { name: 'Disable this link?' });
    await expect(dialog).toBeVisible();
    await expect(dialog).toContainText(slug);
    await expect(
      dialog.getByRole('button', { name: 'Disable link' }),
    ).toBeVisible();

    await dialog.getByRole('button', { name: 'Cancel' }).click();
    await expect(dialog).toHaveCount(0);
    await expect(row).toContainText('active');
    expect(mutations).toEqual([]);
  });
});

test.describe('URL pairs: search and deep links', () => {
  const alpha = activeSlugs((link) => link.url.includes(ALPHA_HOST));

  test('search filters the rows and resets to page 1', async ({
    page,
    context,
  }) => {
    const requests = await openList(
      page,
      context,
      `?page=2&page_size=5&${SLUG_ASC}`,
    );
    await expectRows(page, ASCENDING.slice(5, 10));

    await searchBox(page).fill('alpha');
    await expectRows(page, alpha.slice(0, 5));
    await expect(page.getByText('Showing 1–5 of 6')).toBeVisible();
    await expect(pager(page).getByText('Page 1 of 2')).toBeVisible();
    // `page` is gone from the URL: back on the first page.
    await expectSearch(page, {
      q: 'alpha',
      page_size: '5',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    await expectLastRequest(requests, {
      q: 'alpha',
      page: '1',
      page_size: '5',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    // Typing was debounced into one request.
    expect(requests).toHaveLength(2);

    await searchBox(page).fill('');
    await expectRows(page, ASCENDING.slice(0, 5));
    await expect(page.getByText('Showing 1–5 of 12')).toBeVisible();
    await expectSearch(page, {
      page_size: '5',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
  });

  test('a search with no matches shows the empty state', async ({
    page,
    context,
  }) => {
    const requests = await openList(page, context);
    await expectRowSet(page, ACTIVE_SLUGS);

    await searchBox(page).fill('zzz-no-such-link');
    await expect(page.getByText('No matching URL pairs')).toBeVisible();
    await expect(
      page.getByText('No URL pair matches the current filters.'),
    ).toBeVisible();
    await expect(page.getByText('No results', { exact: true })).toBeVisible();
    await expect(table(page)).toHaveCount(0);
    await expect(page.getByRole('alert')).toHaveCount(0);
    await expectLastRequest(requests, {
      ...DEFAULT_QUERY,
      q: 'zzz-no-such-link',
    });

    // The same state straight from a link.
    await page.goto(appUrl(`${PAGE_PATH}?q=zzz-no-such-link`));
    await expect(page.getByText('No matching URL pairs')).toBeVisible();
    await expect(searchBox(page)).toHaveValue('zzz-no-such-link');
  });

  test('a shared deep link restores the same state, also after a reload', async ({
    page,
    context,
  }) => {
    const search = `?page=2&page_size=2&${SLUG_ASC}&q=alpha`;
    const state = {
      page: '2',
      page_size: '2',
      sort_by: 'slug',
      sort_direction: 'asc',
      q: 'alpha',
    };
    const requests = await openList(page, context, search);

    const expectState = async (): Promise<void> => {
      await expectRows(page, alpha.slice(2, 4));
      await expect(page.getByText('Showing 3–4 of 6')).toBeVisible();
      await expect(pager(page).getByText('Page 2 of 3')).toBeVisible();
      await expect(searchBox(page)).toHaveValue('alpha');
      await expect(
        page.getByRole('combobox', { name: 'Rows per page' }),
      ).toHaveValue('2');
      await expect(
        page.getByRole('columnheader', { name: /Short code/ }),
      ).toHaveAttribute('aria-sort', 'ascending');
      await expectSearch(page, state);
    };

    await expectState();
    expect(requests).toEqual([state]);

    await page.reload();
    await expectState();
    expect(requests).toEqual([state, state]);
  });
});

test.describe('URL pairs: robustness', () => {
  test('a non-default top-bar range and timezone do not break the list', async ({
    page,
    context,
  }) => {
    const requests = await openList(page, context, `?${SLUG_ASC}`);
    await expectRows(page, ASCENDING);

    await page
      .getByRole('combobox', { name: 'Time range' })
      .selectOption('30d');
    await page.getByRole('combobox', { name: 'Timezone' }).selectOption('utc');
    await expectSearch(page, {
      range: '30d',
      tz: 'utc',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    await expectRows(page, ASCENDING);

    // Keep using the list with the range set: sort, page size, search.
    await sortButton(page, 'Short code').click();
    await expectRows(page, DESCENDING);
    await searchBox(page).fill('beta');
    await expectRows(
      page,
      activeSlugs((link) => !link.url.includes(ALPHA_HOST)).reverse(),
    );
    await expectSearch(page, {
      range: '30d',
      tz: 'utc',
      q: 'beta',
      sort_by: 'slug',
      sort_direction: 'desc',
    });
    await expectLastRequest(requests, {
      ...DEFAULT_QUERY,
      q: 'beta',
      sort_by: 'slug',
      sort_direction: 'desc',
    });

    // A custom calendar range puts `from`/`to`/`bucket` into the page URL;
    // none of them may reach the list route (recordListRequests asserts
    // every parameter name, the page watcher any 400).
    await page.goto(
      appUrl(
        `${PAGE_PATH}?range=custom&from=2026-11-01&to=2026-11-30` +
          `&bucket=week&tz=utc&page_size=5&${SLUG_ASC}`,
      ),
    );
    await expectRows(page, ASCENDING.slice(0, 5));
    await expect(page.getByText('Showing 1–5 of 12')).toBeVisible();
    await expectLastRequest(requests, {
      page: '1',
      page_size: '5',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    await expect(page.getByRole('alert')).toHaveCount(0);

    // The range follows the operator across pages and back.
    const nav = page.getByRole('navigation', { name: 'Main navigation' });
    await nav.getByRole('link', { name: 'Dashboard' }).click();
    await expect(
      page.getByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeVisible();
    await nav.getByRole('link', { name: 'URL Pairs' }).click();
    await expectRowSet(page, ACTIVE_SLUGS);
    await expectLastRequest(requests, DEFAULT_QUERY);
    await expect(page.getByRole('alert')).toHaveCount(0);
  });

  test('a hand-edited invalid URL falls back to the defaults without an error', async ({
    page,
    context,
  }) => {
    const requests = await openList(page, context, '?page=0&sort_by=evil');
    await expectRowSet(page, ACTIVE_SLUGS);
    await expect(page.getByText('Showing 1–12 of 12')).toBeVisible();
    await expect(page.getByRole('alert')).toHaveCount(0);
    await expect(
      page.getByRole('columnheader', { name: /Created/ }),
    ).toHaveAttribute('aria-sort', 'descending');
    expect(requests).toEqual([DEFAULT_QUERY]);

    // Everything wrong at once, including keys this list does not own and
    // a repeated one: nothing of it reaches the server.
    await page.goto(
      appUrl(
        `${PAGE_PATH}?page=abc&page_size=0&sort_by=slug&sort_direction=up` +
          '&status=bogus&evil=1&short_code=e2e-01&page=2&q=%01',
      ),
    );
    // First value of a repeated key wins; `page_size=0` is raised to 1; a
    // valid sort field with an unknown direction gets the default one.
    await expectRows(page, DESCENDING.slice(0, 1));
    await expect(page.getByRole('alert')).toHaveCount(0);
    await expectLastRequest(requests, {
      page: '1',
      page_size: '1',
      sort_by: 'slug',
      sort_direction: 'desc',
    });
  });

  test('a page number beyond the server offset cap is clamped, not refused', async ({
    page,
    context,
  }) => {
    // Unclamped, page 99999999 would be `400 invalid_request` ("page is
    // out of range"); the page sends the last page the server accepts and
    // then moves to the real last page.
    const requests = await openList(
      page,
      context,
      `?page=99999999&page_size=500&${SLUG_ASC}`,
    );
    await expectRows(page, ASCENDING);
    await expect(page.getByText('Showing 1–12 of 12')).toBeVisible();
    await expect(page.getByRole('alert')).toHaveCount(0);
    expect(requests.map((query) => query.page)).toEqual(['2001', '1']);
  });
});
