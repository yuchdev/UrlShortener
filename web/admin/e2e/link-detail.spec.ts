import type { Locator, Page, Request, Response } from '@playwright/test';

import {
  analyticsPublicUrl,
  analyticsUrl,
  API,
  appUrl,
  SKIP_DESCRIPTION,
} from './env';
import {
  expect,
  signInAsAdmin,
  signInToAnalytics,
  SKIP_SUITE,
  test,
} from './fixtures';
import {
  CREDENTIAL_REFERRER_STORED,
  ensureStatsTraffic,
  ensureViewTraffic,
  expectNoReferrerSecrets,
  HOSTILE_AGENT,
  lifetimeFigures,
  patchUrlPair,
  requestShortLink,
  SITE_REFERRER_STORED,
  signInApi,
  STATS_HITS,
  STATS_SLUG,
  VIEW_DIRECT_COUNT,
  VIEW_HITS,
  VIEW_REFERRERS,
  VIEW_SLUG,
  type ApiSession,
} from './linkTraffic';
import { DELETED_LINK } from './seed';

/**
 * The link pages of the console against the REAL backend: a link's detail
 * (`/admin/url-pairs/{slug}`, `/admin/analytics/links/{slug}`), its
 * disable / enable / edit actions, its analytics after real redirects, and
 * the link-analytics list.
 *
 * Runs on the analytics backend (the one with a public listener), on links
 * seeded for these specs (`LINK_PAGE_LINKS` in `seed.ts`) - except the
 * soft-deleted link, which is `e2e-gone` of the first backend and is only
 * read. Every test signs
 * in through the UI and so has a session - and read / mutation budgets -
 * of its own. Each test also passes the suite's guard: no console error,
 * no CSP violation, no failed response other than the ones a negative
 * test announces with `problems.expectFailure`.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const countFormat = new Intl.NumberFormat('en-US');

function detailApi(slug: string): string {
  return `${API}/url-pairs/${slug}`;
}

function analyticsApi(slug: string, part?: string): string {
  const base = `${API}/analytics/links/${slug}`;
  return part === undefined ? base : `${base}/${part}`;
}

let reader: ApiSession;

test.beforeAll(async ({ playwright }) => {
  if (SKIP_SUITE()) {
    return;
  }
  reader = await signInApi(() => playwright.request.newContext());
  await ensureViewTraffic(reader.api);
});

test.afterAll(async () => {
  await reader.api.dispose();
});

/** The link's `status`, read from the API by a session of its own. */
async function statusOf(slug: string): Promise<string> {
  const response = await reader.api.get(analyticsUrl(detailApi(slug)));
  expect(response.status()).toBe(200);
  return ((await response.json()) as { status: string }).status;
}

/** Every request the page sends to the admin API, minus the session ones. */
function recordApiRequests(page: Page): Request[] {
  const requests: Request[] = [];
  page.on('request', (request) => {
    const { pathname } = new URL(request.url());
    if (
      pathname.startsWith(`${API}/`) &&
      !pathname.startsWith(`${API}/auth/`)
    ) {
      requests.push(request);
    }
  });
  return requests;
}

function patchesOf(requests: readonly Request[]): Request[] {
  return requests.filter((request) => request.method() === 'PATCH');
}

/** The JSON body of the next `200` answer of an API path. */
function nextJson<T>(page: Page, path: string): Promise<T> {
  return page
    .waitForResponse(
      (response: Response) =>
        new URL(response.url()).pathname === path && response.status() === 200,
    )
    .then((response) => response.json() as Promise<T>);
}

async function openDetail(page: Page, slug: string, query = ''): Promise<void> {
  await page.goto(analyticsUrl(`/admin/url-pairs/${slug}${query}`));
  await expect(
    page.getByRole('heading', { level: 1, name: `Link ${slug}` }),
  ).toBeVisible();
  await expect(linkCard(page)).toBeVisible();
}

/** The identity card of the detail page. */
function linkCard(page: Page): Locator {
  return page.getByRole('region', { name: 'Link', exact: true });
}

/** The status badge inside the identity card. */
function cardStatus(page: Page): Locator {
  return linkCard(page)
    .locator('div')
    .filter({ has: page.getByText('Status', { exact: true }) })
    .last()
    .locator('dd');
}

function metric(page: Page, name: string): Locator {
  return page.getByRole('group', { name, exact: true });
}

/** Number of pixels of a canvas that are not fully transparent. */
function paintedPixels(canvas: Locator): Promise<number> {
  return canvas.evaluate((element) => {
    const target = element as HTMLCanvasElement;
    const context = target.getContext('2d');
    if (context === null) {
      return -1;
    }
    const { data } = context.getImageData(0, 0, target.width, target.height);
    let painted = 0;
    for (let index = 3; index < data.length; index += 4) {
      if (data[index] !== 0) {
        painted += 1;
      }
    }
    return painted;
  });
}

/** Accessible name of the element that has focus. */
function focusedLabel(page: Page): Promise<string> {
  return page.evaluate(() => {
    const active = document.activeElement;
    return (
      active?.getAttribute('aria-label') ?? active?.textContent?.trim() ?? ''
    );
  });
}

/** Presses Tab until the element with this accessible name has focus. */
async function tabTo(page: Page, label: string): Promise<void> {
  for (let presses = 0; presses < 80; presses += 1) {
    if ((await focusedLabel(page)) === label) {
      return;
    }
    await page.keyboard.press('Tab');
  }
  throw new Error(`Tab never reached "${label}"`);
}

test.describe('link detail: addressing', () => {
  test('opens from the URL-pair list and from the analytics list', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    await page.goto(analyticsUrl(`/admin/url-pairs?q=${VIEW_SLUG}`));
    const table = page.getByRole('table', { name: 'URL pairs' });
    await table.getByRole('link', { name: VIEW_SLUG, exact: true }).click();
    await expect(page).toHaveURL(analyticsUrl(`/admin/url-pairs/${VIEW_SLUG}`));
    await expect(
      page.getByRole('heading', { level: 1, name: `Link ${VIEW_SLUG}` }),
    ).toBeVisible();
    await expect(linkCard(page)).toContainText(
      'https://alpha.example.com/link-page/view',
    );

    await page.getByRole('link', { name: 'Link analytics' }).first().click();
    await expect(page).toHaveURL(/\/admin\/analytics\/links(\?|$)/);
    await page
      .getByRole('table', { name: 'Link analytics' })
      .getByRole('link', { name: VIEW_SLUG, exact: true })
      .click();
    await expect(page).toHaveURL(
      new RegExp(`/admin/analytics/links/${VIEW_SLUG}(\\?|$)`),
    );
    await expect(linkCard(page)).toBeVisible();
    await expect(metric(page, 'Redirects in range')).toBeVisible();
  });

  test('deep links work on both routes and ask for exactly the link and its analytics', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    for (const route of ['url-pairs', 'analytics/links']) {
      const requests = recordApiRequests(page);
      const events = nextJson(page, analyticsApi(VIEW_SLUG, 'events'));
      await page.goto(analyticsUrl(`/admin/${route}/${VIEW_SLUG}`));
      await events;
      await expect(linkCard(page)).toBeVisible();
      await expect(
        page.getByRole('table', { name: 'Recent redirect events' }),
      ).toBeVisible();
      await expect
        .poll(() =>
          [
            ...new Set(
              requests.map((request) => new URL(request.url()).pathname),
            ),
          ]
            .sort()
            .join('\n'),
        )
        .toBe(
          [
            analyticsApi(VIEW_SLUG),
            analyticsApi(VIEW_SLUG, 'events'),
            analyticsApi(VIEW_SLUG, 'referrers'),
            analyticsApi(VIEW_SLUG, 'timeseries'),
            analyticsApi(VIEW_SLUG, 'visitors'),
            detailApi(VIEW_SLUG),
          ].join('\n'),
        );
      // Reading a link never mutates anything.
      expect(requests.every((request) => request.method() === 'GET')).toBe(
        true,
      );
    }
  });

  for (const slug of ['ab', '-abc', 'x'.repeat(65)]) {
    test(`an invalid slug (${slug.slice(0, 12)}) is the invalid-link state, with no API request`, async ({
      page,
    }) => {
      await signInToAnalytics(page);
      const requests = recordApiRequests(page);
      for (const route of ['url-pairs', 'analytics/links']) {
        await page.goto(analyticsUrl(`/admin/${route}/${slug}`));
        await expect(
          page.getByRole('heading', { level: 1, name: 'Invalid link' }),
        ).toBeVisible();
        await expect(
          page.getByText('This is not a valid link address'),
        ).toBeVisible();
        await expect(linkCard(page)).toHaveCount(0);
      }
      // Give a stray request the chance to show up: the session check
      // of the last navigation has been answered by now.
      await expect(
        page.getByRole('link', { name: 'All URL pairs' }),
      ).toBeVisible();
      expect(requests.map((request) => request.url())).toEqual([]);
    });
  }

  test('an unknown slug is the not-found state', async ({ page, problems }) => {
    await signInToAnalytics(page);
    const requests = recordApiRequests(page);
    problems.expectFailure(404, 'GET', detailApi('lnk-nobody'));
    await page.goto(analyticsUrl('/admin/url-pairs/lnk-nobody'));
    await expect(page.getByText('Link not found')).toBeVisible();
    await expect(
      page.getByText('No link has the short code lnk-nobody.'),
    ).toBeVisible();
    await expect(linkCard(page)).toHaveCount(0);
    // The analytics of a link that does not exist are not asked for.
    expect([
      ...new Set(requests.map((request) => new URL(request.url()).pathname)),
    ]).toEqual([detailApi('lnk-nobody')]);
  });
});

test.describe('link detail: disable and enable', () => {
  const SLUG = 'lnk-toggle';
  const TARGET = 'https://alpha.example.com/link-page/toggle';

  test('disable through the dialog stops the public redirect; enable restores it', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    const identity = await page.request.get(analyticsUrl(`${API}/auth/me`));
    const { csrf_token: csrf } = (await identity.json()) as {
      csrf_token: string;
    };
    await openDetail(page, SLUG);
    const requests = recordApiRequests(page);
    await expect(cardStatus(page)).toHaveText('active');
    expect((await requestShortLink({ path: `/${SLUG}` })).status).toBe(302);

    // The dialog names the slug; cancelling sends nothing.
    await page.getByRole('button', { name: `Disable ${SLUG}` }).click();
    const dialog = page.getByRole('dialog', { name: 'Disable this link?' });
    await expect(dialog).toBeVisible();
    await expect(dialog).toContainText(
      `The short link ${SLUG} will stop redirecting until it is enabled again.`,
    );
    await dialog.getByRole('button', { name: 'Cancel' }).click();
    await expect(dialog).toHaveCount(0);
    expect(patchesOf(requests)).toEqual([]);
    expect(await statusOf(SLUG)).toBe('active');

    // Confirm, but hold the server's answer back: nothing may read
    // "disabled" before it has arrived.
    let release: () => void = () => undefined;
    const held = new Promise<void>((resolve) => {
      release = resolve;
    });
    await page.route(`**${detailApi(SLUG)}`, async (route) => {
      if (route.request().method() !== 'PATCH') {
        await route.continue();
        return;
      }
      const response = await route.fetch();
      await held;
      await route.fulfill({ response });
    });
    await page.getByRole('button', { name: `Disable ${SLUG}` }).click();
    await dialog.getByRole('button', { name: 'Disable link' }).click();
    const pending = dialog.getByRole('button', { name: 'Disabling…' });
    await expect(pending).toHaveAttribute('aria-disabled', 'true');
    // The server has already disabled the link ...
    await expect.poll(() => statusOf(SLUG)).toBe('disabled');
    // ... but the page has not been told, so it still says "active".
    await expect(cardStatus(page)).toHaveText('active');
    await expect(page.getByTestId('link-action-status')).toHaveText('');
    // A second activation while in flight sends nothing more.
    await pending.click({ force: true });
    release();

    await expect(page.getByTestId('link-action-status')).toHaveText(
      `Link ${SLUG} disabled.`,
    );
    await expect(dialog).toHaveCount(0);
    await expect(cardStatus(page)).toHaveText('disabled');
    await page.unroute(`**${detailApi(SLUG)}`);

    // Exactly one PATCH, exactly this body, with the session's CSRF token.
    const [disable, ...more] = patchesOf(requests);
    expect(more).toEqual([]);
    expect(disable?.postData()).toBe('{"enabled":false}');
    expect(new URL(disable?.url() ?? '').search).toBe('');
    expect(disable?.headers()['x-csrf-token']).toBe(csrf);
    expect(disable?.headers()['content-type']).toBe('application/json');

    // T-161: the PUBLIC redirect is refused, in both forms.
    for (const path of [`/${SLUG}`, `/r/${SLUG}`]) {
      const refused = await requestShortLink({ path });
      expect([path, refused.status, refused.location]).toEqual([
        path,
        410,
        null,
      ]);
    }

    // Enabling needs no confirmation and restores the redirect.
    await page.getByRole('button', { name: `Enable ${SLUG}` }).click();
    await expect(page.getByTestId('link-action-status')).toHaveText(
      `Link ${SLUG} enabled.`,
    );
    await expect(cardStatus(page)).toHaveText('active');
    const patches = patchesOf(requests);
    expect(patches).toHaveLength(2);
    expect(patches[1]?.postData()).toBe('{"enabled":true}');
    const restored = await requestShortLink({ path: `/${SLUG}` });
    expect([restored.status, restored.location]).toEqual([302, TARGET]);
  });

  test('the row of the URL-pair list flips only after the server confirmed', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    await page.goto(analyticsUrl(`/admin/url-pairs?q=${SLUG}&status=all`));
    const row = page
      .getByRole('table', { name: 'URL pairs' })
      .getByRole('row')
      .filter({ has: page.getByRole('link', { name: SLUG, exact: true }) });
    await expect(row).toContainText('active');
    const requests = recordApiRequests(page);

    await row.getByRole('button', { name: `Disable ${SLUG}` }).click();
    const dialog = page.getByRole('dialog', { name: 'Disable this link?' });
    await expect(dialog).toContainText(SLUG);
    await expect(row).toContainText('active');
    await dialog.getByRole('button', { name: 'Disable link' }).click();
    await expect(page.getByTestId('link-action-status')).toHaveText(
      `Link ${SLUG} disabled.`,
    );
    await expect(row).toContainText('disabled');
    expect((await requestShortLink({ path: `/${SLUG}` })).status).toBe(410);

    await row.getByRole('button', { name: `Enable ${SLUG}` }).click();
    await expect(page.getByTestId('link-action-status')).toHaveText(
      `Link ${SLUG} enabled.`,
    );
    await expect(row).toContainText('active');
    expect(patchesOf(requests).map((request) => request.postData())).toEqual([
      '{"enabled":false}',
      '{"enabled":true}',
    ]);
    expect((await requestShortLink({ path: `/${SLUG}` })).status).toBe(302);
  });

  test('keyboard only: open, Tab stays in the dialog, Escape cancels, focus returns', async ({
    page,
  }) => {
    const slug = 'lnk-keys';
    await signInToAnalytics(page);
    await openDetail(page, slug);
    const requests = recordApiRequests(page);
    const disable = page.getByRole('button', { name: `Disable ${slug}` });
    await expect(disable).toBeVisible();

    await tabTo(page, `Disable ${slug}`);
    await expect(disable).toBeFocused();
    await page.keyboard.press('Enter');
    const dialog = page.getByRole('dialog', { name: 'Disable this link?' });
    await expect(dialog).toBeVisible();
    const cancel = dialog.getByRole('button', { name: 'Cancel' });
    const confirm = dialog.getByRole('button', { name: 'Disable link' });
    // Focus starts on the safe choice and cannot leave the dialog.
    await expect(cancel).toBeFocused();
    await page.keyboard.press('Tab');
    await expect(confirm).toBeFocused();
    await page.keyboard.press('Tab');
    await expect(cancel).toBeFocused();
    await page.keyboard.press('Shift+Tab');
    await expect(confirm).toBeFocused();

    await page.keyboard.press('Escape');
    await expect(dialog).toHaveCount(0);
    await expect(disable).toBeFocused();
    expect(patchesOf(requests)).toEqual([]);
    expect(await statusOf(slug)).toBe('active');

    // The whole action by keyboard, and back again.
    await page.keyboard.press('Enter');
    await expect(cancel).toBeFocused();
    await page.keyboard.press('Tab');
    await page.keyboard.press('Enter');
    await expect(page.getByTestId('link-action-status')).toHaveText(
      `Link ${slug} disabled.`,
    );
    await expect(cardStatus(page)).toHaveText('disabled');
    expect((await requestShortLink({ path: `/${slug}` })).status).toBe(410);

    await tabTo(page, `Enable ${slug}`);
    await page.keyboard.press('Enter');
    await expect(page.getByTestId('link-action-status')).toHaveText(
      `Link ${slug} enabled.`,
    );
    await expect(cardStatus(page)).toHaveText('active');
    expect((await requestShortLink({ path: `/${slug}` })).status).toBe(302);
  });

  test('a refused mutation (403) changes nothing and says why', async ({
    page,
    problems,
  }) => {
    const slug = 'lnk-csrf';
    await signInToAnalytics(page);
    await openDetail(page, slug);
    const requests = recordApiRequests(page);
    // The request is tampered with on its way out: the CSRF token is
    // removed, which the server must refuse.
    await page.route(`**${detailApi(slug)}`, async (route) => {
      const headers = { ...route.request().headers() };
      delete headers['x-csrf-token'];
      await route.continue({ headers });
    });
    problems.expectFailure(403, 'PATCH', detailApi(slug));

    await page.getByRole('button', { name: `Disable ${slug}` }).click();
    const dialog = page.getByRole('dialog', { name: 'Disable this link?' });
    await dialog.getByRole('button', { name: 'Disable link' }).click();
    const alert = dialog.getByRole('alert');
    await expect(alert).toContainText(
      `Disabling link ${slug} failed: Request not accepted`,
    );
    await expect(alert).toContainText('nothing was changed');
    await expect(alert).toContainText('Code: csrf_failed');
    await expect(alert).toContainText(/Request ID: [0-9a-f]{32}/);
    // The dialog is still open for another try or a cancel.
    await expect(
      dialog.getByRole('button', { name: 'Disable link' }),
    ).toHaveAttribute('aria-disabled', 'false');
    await dialog.getByRole('button', { name: 'Cancel' }).click();
    await expect(dialog).toHaveCount(0);

    await expect(cardStatus(page)).toHaveText('active');
    await expect(page.getByTestId('link-action-status')).toHaveText('');
    expect(patchesOf(requests)).toHaveLength(1);
    expect(await statusOf(slug)).toBe('active');
    const live = await requestShortLink({ path: `/${slug}` });
    expect(live.status).toBe(302);
  });
});

test.describe('link detail: edit', () => {
  const SLUG = 'lnk-edit';

  test('sends only the changed fields; the saved values survive a reload', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    await openDetail(page, SLUG);
    const requests = recordApiRequests(page);
    await expect(linkCard(page).getByRole('list', { name: 'Tags' })).toHaveText(
      'before',
    );

    await page.getByRole('button', { name: 'Edit', exact: true }).click();
    const form = page.getByRole('form', { name: `Edit link ${SLUG}` });
    await expect(form).toBeVisible();
    // The form shows what the server holds right now (T-166) ...
    await expect(form.getByLabel('Tags')).toHaveValue('before');
    // ... and offers nothing for the immutable fields.
    await expect(form).toContainText(
      'Short code, target URL and redirect type cannot be changed.',
    );
    expect(
      await form
        .locator('input, textarea, select')
        .evaluateAll((controls) =>
          controls.map(
            (control) =>
              (control as HTMLInputElement).labels?.[0]?.textContent ?? '',
          ),
        ),
    ).toEqual([
      'Tags',
      'Metadata',
      'Campaign name',
      'Campaign source',
      'Campaign medium',
      'Campaign term',
      'Campaign content',
      'Campaign ID',
      'Expiry',
    ]);
    for (const immutable of [/short code/i, /slug/i, /target/i, /redirect/i]) {
      await expect(form.getByLabel(immutable)).toHaveCount(0);
    }
    const save = form.getByRole('button', { name: 'Save changes' });
    await expect(save).toHaveAttribute('aria-disabled', 'true');
    // The expiry control reflects the link: it has none, so there is
    // nothing to keep but "never" and nothing to remove.
    const expiryMode = form.getByLabel('Expiry', { exact: true });
    await expect(expiryMode).toHaveValue('keep');
    await expect(expiryMode.locator('option')).toHaveText([
      'Keep: never expires',
      'Set an expiry',
    ]);
    await expect(form).toContainText('Current expiry: none');

    await form.getByLabel('Tags').fill('after, e2e');
    await form.getByLabel('Campaign name').fill('autumn');
    await expiryMode.selectOption('set');
    const newExpiry = form.getByLabel('New expiry (UTC)');
    await expect(newExpiry).toHaveValue('');
    // The server would take a past moment (the link then is `expired`);
    // the form warns and does not send it.
    await newExpiry.fill('2020-01-01T00:00:00Z');
    await expect(form.getByText('The expiry must be in the future.')).toBeVisible();
    await expect(save).toHaveAttribute('aria-disabled', 'true');
    await save.click({ force: true });
    expect(patchesOf(requests)).toEqual([]);
    await newExpiry.fill('2090-01-01T00:00:00Z');
    await expect(save).toHaveAttribute('aria-disabled', 'false');
    await save.click();
    await expect(
      page.getByText(`Changes to link ${SLUG} saved.`),
    ).toBeVisible();
    await expect(form).toHaveCount(0);

    // One PATCH holding exactly the three changed fields: metadata was
    // not touched and is not sent.
    const patches = patchesOf(requests);
    expect(patches).toHaveLength(1);
    expect(JSON.parse(patches[0]?.postData() ?? 'null')).toEqual({
      tags: ['after', 'e2e'],
      campaign: { name: 'autumn' },
      expires_at: '2090-01-01T00:00:00Z',
    });

    await page.reload();
    await expect(
      linkCard(page).getByRole('list', { name: 'Tags' }).getByRole('listitem'),
    ).toHaveText(['after', 'e2e']);
    await expect(
      linkCard(page)
        .getByRole('list', { name: 'Campaign' })
        .getByRole('listitem'),
    ).toHaveText([/^name:\s*autumn$/]);
    // The saved expiry is what the server now reports ...
    const view = (await (
      await reader.api.get(analyticsUrl(detailApi(SLUG)))
    ).json()) as { expires_at: string | null; status: string };
    expect([view.status, view.expires_at]).toEqual([
      'active',
      '2090-01-01T00:00:00Z',
    ]);
    // ... what the reloaded card shows ...
    await expect(
      linkCard(page).locator('time[datetime="2090-01-01T00:00:00.000Z"]'),
    ).toBeVisible();
    await expect(linkCard(page).getByText('Never')).toHaveCount(0);
    // ... and what the edit form starts from.
    await page.getByRole('button', { name: 'Edit', exact: true }).click();
    await expect(form).toBeVisible();
    await expect(form.getByLabel('Expiry', { exact: true })).toHaveValue('keep');
    await expect(form.getByLabel('Expiry', { exact: true }).locator('option')).toHaveText([
      'Keep the current expiry',
      'Change the expiry',
      'Remove the expiry',
    ]);
    await expect(
      form.locator('time[datetime="2090-01-01T00:00:00.000Z"]'),
    ).toBeVisible();
    await form.getByLabel('Expiry', { exact: true }).selectOption('set');
    await expect(form.getByLabel('New expiry (UTC)')).toHaveValue(
      '2090-01-01T00:00:00Z',
    );
    // Unchanged, it is not a change.
    await expect(
      form.getByRole('button', { name: 'Save changes' }),
    ).toHaveAttribute('aria-disabled', 'true');

    // Removing it is one PATCH with exactly `null`, and reads "Never".
    await form.getByLabel('Expiry', { exact: true }).selectOption('clear');
    await form.getByRole('button', { name: 'Save changes' }).click();
    await expect(form).toHaveCount(0);
    await expect(linkCard(page).getByText('Never')).toBeVisible();
    const afterReload = patchesOf(requests);
    expect(afterReload).toHaveLength(2);
    expect(afterReload[1]?.postData()).toBe('{"expires_at":null}');
    await expect
      .poll(async () => {
        const read = await reader.api.get(analyticsUrl(detailApi(SLUG)));
        return ((await read.json()) as { expires_at: string | null })
          .expires_at;
      })
      .toBeNull();
    // Slug, target and redirect type are what they were.
    await expect(linkCard(page)).toContainText(
      'https://alpha.example.com/link-page/edit',
    );
    await expect(linkCard(page)).toContainText('temporary');
    expect((await requestShortLink({ path: `/${SLUG}` })).status).toBe(302);
  });
});

test.describe('link detail: analytics after real redirects', () => {
  interface Summary {
    redirects: number;
    last_redirect: string | null;
    tracking: { available: boolean };
  }
  interface Series {
    buckets: { bucket_start: number; count: number }[];
  }
  interface Referrers {
    items: { referrer: string; count: number }[];
    truncated: boolean;
  }
  interface Events {
    items: {
      occurred_at: number;
      status_code: number;
      domain: string;
      referrer: string;
      user_agent: string;
    }[];
    total: number;
  }

  test('summary, timeline, referrers and events show what the API holds', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    let dialogs = 0;
    page.on('dialog', (dialog) => {
      dialogs += 1;
      void dialog.dismiss();
    });
    const summaryAnswer = nextJson<Summary>(page, analyticsApi(VIEW_SLUG));
    const seriesAnswer = nextJson<Series>(
      page,
      analyticsApi(VIEW_SLUG, 'timeseries'),
    );
    const referrersAnswer = nextJson<Referrers>(
      page,
      analyticsApi(VIEW_SLUG, 'referrers'),
    );
    const eventsAnswer = nextJson<Events>(
      page,
      analyticsApi(VIEW_SLUG, 'events'),
    );
    await openDetail(page, VIEW_SLUG, '?tz=utc');
    const [summary, series, referrers, events] = await Promise.all([
      summaryAnswer,
      seriesAnswer,
      referrersAnswer,
      eventsAnswer,
    ]);

    // Summary: the redirects of the range, labelled as such.
    expect(summary.redirects).toBe(VIEW_HITS.length);
    await expect(
      metric(page, 'Redirects in range').getByTestId('metric-value'),
    ).toHaveAttribute('title', countFormat.format(summary.redirects));
    const summarySection = page.getByRole('region', { name: 'Summary' });
    await expect(summarySection).toContainText(/Data for .+ – .+/);
    await expect(summarySection).toContainText(
      'Last redirect (all time, whatever the range):',
    );
    expect(summary.last_redirect).not.toBeNull();
    await expect(
      summarySection.locator(
        `time[datetime="${new Date(summary.last_redirect ?? '').toISOString()}"]`,
      ),
    ).toBeVisible();

    // Tracking is not collected: said in words, never shown as zero.
    expect(summary.tracking).toEqual({ available: false });
    for (const name of [
      'Unique visitors',
      'Unique fingerprints',
      'Unique IPs',
      'Suspicious share (%)',
    ]) {
      await expect(metric(page, name)).toHaveAttribute(
        'data-state',
        'not-collected',
      );
      await expect(metric(page, name)).toContainText('Not collected yet');
    }
    const visitors = page.getByRole('region', { name: 'Visitor profiles' });
    await expect(visitors).toContainText('Not collected yet');
    await expect(visitors.getByRole('table')).toHaveCount(0);

    // Timeline: a painted canvas, and a data table with the API's series.
    const figure = page.getByRole('figure', { name: 'Redirects over time' });
    const canvas = figure.locator('canvas');
    await expect(canvas).toBeVisible();
    await expect.poll(() => paintedPixels(canvas)).toBeGreaterThan(200);
    expect(series.buckets.reduce((sum, point) => sum + point.count, 0)).toBe(
      VIEW_HITS.length,
    );
    const data = figure.getByRole('table', {
      name: 'Redirects over time: data',
    });
    await expect(data.locator('tbody tr')).toHaveCount(series.buckets.length);
    await expect(data.locator('tbody td')).toHaveText(
      series.buckets.map((point) => countFormat.format(point.count)),
    );

    // Referrers: the real ones, direct traffic by name.
    expect(referrers.items).toEqual(VIEW_REFERRERS);
    expect(referrers.truncated).toBe(false);
    const referrerTable = page.getByRole('table', { name: 'Referrers' });
    await expect(referrerTable.locator('tbody tr > td:first-child')).toHaveText(
      referrers.items.map((item) =>
        item.referrer === '' ? 'Direct / none' : item.referrer,
      ),
    );
    await expect(
      referrerTable.locator('tbody tr > td:nth-child(2)'),
    ).toHaveText(referrers.items.map((item) => countFormat.format(item.count)));
    await expect(referrerTable.getByRole('link')).toHaveCount(0);
    await expect(page.getByRole('note')).toHaveCount(0);
    await expect(
      referrerTable.getByRole('columnheader').first(),
    ).toHaveText('Referring site');
    // The server keeps the origin of a referrer. The one sent with
    // credentials, a path, a query string and a fragment is exactly this
    // row, `https://cred.example`:
    const referrerRow = (referrer: string): Locator =>
      referrerTable
        .locator('tbody tr')
        .filter({ has: page.getByText(referrer, { exact: true }) });
    await expect(referrerRow(CREDENTIAL_REFERRER_STORED)).toHaveCount(1);
    await expect(
      referrerRow(CREDENTIAL_REFERRER_STORED).locator('td').nth(1),
    ).toHaveText('1');
    // `https://site.example/a` and `https://site.example/b?x=1` are ONE
    // row, `https://site.example`, of 2.
    await expect(referrerRow(SITE_REFERRER_STORED)).toHaveCount(1);
    await expect(
      referrerRow(SITE_REFERRER_STORED).locator('td').nth(1),
    ).toHaveText('2');
    await expect(
      referrerTable.locator('tbody tr').filter({ hasText: 'site.example' }),
    ).toHaveCount(1);
    // The `android-app://` redirect is under "Direct / none", with the
    // two that carried no referrer.
    await expect(referrerRow('Direct / none')).toHaveCount(1);
    await expect(
      referrerRow('Direct / none').locator('td').nth(1),
    ).toHaveText(String(VIEW_DIRECT_COUNT));
    await expect(referrerTable).not.toContainText('android-app');
    expectNoReferrerSecrets(JSON.stringify(referrers), 'the referrers answer');
    expectNoReferrerSecrets(JSON.stringify(events), 'the events answer');

    // Events: the rows of the API, in its order, as text.
    expect(events.total).toBe(VIEW_HITS.length);
    const eventTable = page.getByRole('table', {
      name: 'Recent redirect events',
    });
    await expect(eventTable.getByRole('columnheader')).toHaveText([
      'Time',
      'Status',
      'Domain',
      'Referring site',
      'User agent',
    ]);
    await expect(eventTable.locator('tbody tr')).toHaveCount(
      events.items.length,
    );
    await expect(eventTable.locator('tbody tr > td:nth-child(2)')).toHaveText(
      events.items.map((item) => String(item.status_code)),
    );
    await expect(eventTable.locator('tbody tr > td:nth-child(4)')).toHaveText(
      events.items.map((item) => (item.referrer === '' ? '—' : item.referrer)),
    );
    await expect(eventTable.locator('tbody tr > td:nth-child(5)')).toHaveText(
      events.items.map((item) => item.user_agent),
    );
    // The hostile user agent is on screen as its characters ...
    expect(events.items.map((item) => item.user_agent)).toContain(
      HOSTILE_AGENT,
    );
    await expect(
      eventTable.getByText(HOSTILE_AGENT, { exact: true }),
    ).toBeVisible();
    // ... and created nothing: no element, no handler, no dialog. (That
    // no CSP violation was reported is checked for every test.)
    await expect(page.locator('img')).toHaveCount(0);
    await expect(page.locator('[onerror]')).toHaveCount(0);
    expect(dialogs).toBe(0);
    // No visitor identifier anywhere in the events table.
    await expect(eventTable).not.toContainText(/hash|client id|visitor/i);
    // The origin is in the events table too, and nothing of what the
    // server dropped - password, path, query string, fragment, the app
    // referrer - is anywhere on the page: not in its text, not in an
    // attribute.
    await expect(
      eventTable.getByText(CREDENTIAL_REFERRER_STORED, { exact: true }),
    ).toHaveCount(1);
    await expect(
      eventTable.getByText(SITE_REFERRER_STORED, { exact: true }),
    ).toHaveCount(2);
    await expect(
      eventTable.locator('tbody tr > td:nth-child(4)').getByText('—', {
        exact: true,
      }),
    ).toHaveCount(VIEW_DIRECT_COUNT);
    expectNoReferrerSecrets(
      await page.locator('main').innerText(),
      'the text of the page',
    );
    const markup = await page.locator('main').innerHTML();
    for (const dropped of [
      'user:pw',
      'pw@',
      'token=',
      '#frag',
      'cred.example/',
      'site.example/',
      'x=1',
      'android-app',
      'com.example.app',
    ]) {
      expect(markup, `"${dropped}" in the markup`).not.toContain(dropped);
    }
  });

  test('"Open short link" opens a new tab without touching the console tab', async ({
    page,
    context,
  }) => {
    await signInToAnalytics(page);
    await openDetail(page, VIEW_SLUG);
    const link = linkCard(page).getByRole('link', {
      name: `Open short link ${VIEW_SLUG} in a new tab`,
    });
    // Built from the short URL the server derives from its base domain.
    await expect(link).toHaveAttribute(
      'href',
      analyticsPublicUrl(`/${VIEW_SLUG}`),
    );
    await expect(link).toHaveAttribute('target', '_blank');
    await expect(link).toHaveAttribute('rel', 'noopener noreferrer');
    // The target URL itself is text, not a link.
    await expect(
      linkCard(page).getByRole('link', { name: /alpha\.example\.com/ }),
    ).toHaveCount(0);

    // Answer the new tab locally: the short link is not really followed,
    // so it adds no click event and contacts no outside host.
    let followed = 0;
    await context.route(analyticsPublicUrl('/**'), async (route) => {
      followed += 1;
      await route.fulfill({
        status: 200,
        contentType: 'text/plain',
        body: 'answered by the test',
      });
    });
    const before = page.url();
    const opened = context.waitForEvent('page');
    await link.click();
    const popup = await opened;
    await expect.poll(() => followed).toBeGreaterThanOrEqual(1);
    // `noopener`: the new tab has no handle on the console.
    await popup.waitForLoadState();
    expect(new URL(popup.url()).pathname).toBe(`/${VIEW_SLUG}`);
    expect(await popup.evaluate(() => window.opener === null)).toBe(true);
    // `noreferrer`: the console's address is not sent along either.
    expect(await popup.evaluate(() => document.referrer)).toBe('');
    expect(page.url()).toBe(before);
    await expect(linkCard(page)).toBeVisible();
    await popup.close();
    await context.unroute(analyticsPublicUrl('/**'));
  });
});

test.describe('link analytics list', () => {
  interface List {
    items: { slug: string; redirects: number; last_redirect: string | null }[];
    tracking: { available: boolean };
  }

  test('labels lifetime and range columns apart and reads "Not collected yet"', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    const answer = nextJson<List>(page, `${API}/analytics/links`);
    await page.goto(analyticsUrl(`/admin/analytics/links?q=${VIEW_SLUG}`));
    const list = await answer;
    const table = page.getByRole('table', { name: 'Link analytics' });
    await expect(table.getByRole('columnheader')).toHaveText([
      /^Short code/,
      'Target URL',
      /^Created/,
      'Redirects (all time)',
      'Unique visitors (in range)',
      'Unique IPs (in range)',
      'Unique fingerprints (in range)',
      'Last redirect (all time)',
      'Suspicious % (in range)',
      'Status',
      'Actions',
    ]);
    await expect(
      page.getByText('The date range applies to the “in range” columns only'),
    ).toBeVisible();

    // One answer-wide flag decides the tracking columns of every row.
    expect(list.tracking).toEqual({ available: false });
    const row = table
      .getByRole('row')
      .filter({
        has: page.getByRole('link', { name: VIEW_SLUG, exact: true }),
      });
    await expect(row.getByText('Not collected yet')).toHaveCount(4);
    // The lifetime figure is the API's, shown as a number.
    const item = list.items.find((entry) => entry.slug === VIEW_SLUG);
    expect(item).toBeDefined();
    await expect(row.locator('td').nth(3)).toHaveText(
      countFormat.format(item?.redirects ?? Number.NaN),
    );

    // The range does not reach the lifetime columns: after switching it,
    // the request carries the new range and the same figure comes back.
    const next = nextJson<List>(page, `${API}/analytics/links`);
    await page.getByLabel('Time range').first().selectOption('7d');
    const wider = await next;
    expect(
      wider.items.find((entry) => entry.slug === VIEW_SLUG)?.redirects,
    ).toBe(item?.redirects);
    await expect(row.locator('td').nth(3)).toHaveText(
      countFormat.format(item?.redirects ?? Number.NaN),
    );
  });
});

test.describe('lifetime redirect statistics', () => {
  const N = countFormat.format(STATS_HITS);

  function rowOf(page: Page, table: string): Locator {
    return page
      .getByRole('table', { name: table })
      .getByRole('row')
      .filter({
        has: page.getByRole('link', { name: STATS_SLUG, exact: true }),
      });
  }

  /**
   * The URL-pair list row, the link-analytics list row and the detail
   * page each show the lifetime figures; ends on the detail page.
   */
  async function expectShownEverywhere(
    page: Page,
    lastRedirect: string,
  ): Promise<void> {
    const lastIso = new Date(lastRedirect).toISOString();

    await page.goto(
      analyticsUrl(`/admin/url-pairs?q=${STATS_SLUG}&status=all`),
    );
    const pairRow = rowOf(page, 'URL pairs');
    await expect(
      page
        .getByRole('table', { name: 'URL pairs' })
        .getByRole('columnheader')
        .nth(3),
    ).toHaveText('Redirects');
    await expect(pairRow.locator('td').nth(3)).toHaveText(N);
    await expect(pairRow.locator('td').nth(4).locator('time')).toHaveAttribute(
      'datetime',
      lastRedirect,
    );

    await page.goto(
      analyticsUrl(`/admin/analytics/links?q=${STATS_SLUG}&status=all`),
    );
    const analyticsRow = rowOf(page, 'Link analytics');
    await expect(analyticsRow.locator('td').nth(3)).toHaveText(N);
    await expect(
      analyticsRow.locator('td').nth(7).locator('time'),
    ).toHaveAttribute('datetime', lastIso);

    await openDetail(page, STATS_SLUG);
    await expect(linkCard(page).getByTestId('lifetime-redirects')).toHaveText(
      N,
    );
    // All of them happened within the default range (the last 24 hours).
    await expect(
      metric(page, 'Redirects in range').getByTestId('metric-value'),
    ).toHaveAttribute('title', N);
    await expect(
      page
        .getByRole('region', { name: 'Summary' })
        .locator(`time[datetime="${lastIso}"]`),
    ).toBeVisible();
  }

  test('both lists and the detail agree after real redirects, and no PATCH moves them', async ({
    page,
    playwright,
  }) => {
    test.setTimeout(90_000);
    const session = await signInApi(() => playwright.request.newContext());
    try {
      await ensureStatsTraffic(session.api);
      // Live redirects reach the lifetime figures within a moment ...
      await expect
        .poll(
          async () => (await lifetimeFigures(session.api, STATS_SLUG)).detail[0],
          { timeout: 20_000 },
        )
        .toBe(STATS_HITS);
      // ... and the three routes then say the same thing.
      const start = await lifetimeFigures(session.api, STATS_SLUG);
      const lastRedirect = start.detail[1];
      if (lastRedirect === null) {
        throw new Error('the link was redirected but has no last redirect');
      }
      const figures: [number, string | null] = [STATS_HITS, lastRedirect];
      const everywhere = {
        detail: figures,
        urlPairList: figures,
        analyticsList: figures,
      };
      expect(start).toEqual(everywhere);

      await signInToAnalytics(page);
      await expectShownEverywhere(page, lastRedirect);
      const requests = recordApiRequests(page);

      // PATCH 1, through the edit form: tags.
      await page.getByRole('button', { name: 'Edit', exact: true }).click();
      const form = page.getByRole('form', { name: `Edit link ${STATS_SLUG}` });
      await form.getByLabel('Tags').fill('counted, edited');
      await form.getByRole('button', { name: 'Save changes' }).click();
      await expect(
        page.getByText(`Changes to link ${STATS_SLUG} saved.`),
      ).toBeVisible();
      expect(await lifetimeFigures(session.api, STATS_SLUG)).toEqual(
        everywhere,
      );

      // PATCH 2: the no-op `{}`. The form cannot send one (an unchanged
      // form does not submit), so it goes through the API.
      const noop = await patchUrlPair(session, STATS_SLUG, {});
      expect(noop.status()).toBe(200);
      expect(await lifetimeFigures(session.api, STATS_SLUG)).toEqual(
        everywhere,
      );

      // PATCH 3 and 4, through the dialog: disable, then enable.
      await page.getByRole('button', { name: `Disable ${STATS_SLUG}` }).click();
      await page
        .getByRole('dialog', { name: 'Disable this link?' })
        .getByRole('button', { name: 'Disable link' })
        .click();
      await expect(page.getByTestId('link-action-status')).toHaveText(
        `Link ${STATS_SLUG} disabled.`,
      );
      await expect(cardStatus(page)).toHaveText('disabled');
      expect(await lifetimeFigures(session.api, STATS_SLUG)).toEqual(
        everywhere,
      );
      // The card was refetched after the change and still says N.
      await expect(
        linkCard(page).getByTestId('lifetime-redirects'),
      ).toHaveText(N);
      await page.getByRole('button', { name: `Enable ${STATS_SLUG}` }).click();
      await expect(page.getByTestId('link-action-status')).toHaveText(
        `Link ${STATS_SLUG} enabled.`,
      );
      await expect(cardStatus(page)).toHaveText('active');

      expect(
        patchesOf(requests).map((request) =>
          Object.keys(JSON.parse(request.postData() ?? '{}') as object),
        ),
      ).toEqual([['tags'], ['enabled'], ['enabled']]);
      expect(await lifetimeFigures(session.api, STATS_SLUG)).toEqual(
        everywhere,
      );
      await expectShownEverywhere(page, lastRedirect);
      await expect(
        linkCard(page).getByRole('list', { name: 'Tags' }).getByRole('listitem'),
      ).toHaveText(['counted', 'edited']);
    } finally {
      await session.api.dispose();
    }
  });
});

test.describe('link detail: a soft-deleted link', () => {
  const GONE = DELETED_LINK.slug;

  test('renders read-only: no edit, enable or disable control, and no request but reads', async ({
    page,
  }) => {
    // The deleted link lives on the first backend.
    await signInAsAdmin(page);
    const requests = recordApiRequests(page);
    for (const route of ['url-pairs', 'analytics/links']) {
      await page.goto(appUrl(`/admin/${route}/${GONE}`));
      await expect(
        page.getByRole('heading', { level: 1, name: `Link ${GONE}` }),
      ).toBeVisible();
      await expect(cardStatus(page)).toHaveText('deleted');
      await expect(linkCard(page)).toContainText(DELETED_LINK.url);
      await expect(linkCard(page).getByTestId('lifetime-redirects')).toHaveText(
        '0',
      );
      // Its analytics are served like any other link's.
      await expect(metric(page, 'Redirects in range')).toBeVisible();
      // (It was never redirected: the timeline is the empty state.)
      await expect(
        page
          .getByRole('region', { name: 'Redirect timeline' })
          .getByText('No redirects in this range'),
      ).toBeVisible();
      await expect(
        page.getByRole('region', { name: 'Recent redirect events' }),
      ).toBeVisible();
      // The signed-in admin holds `url_pairs:write`, and still: nothing
      // that would change the link is offered.
      await expect(
        page.getByRole('button', { name: /^(Edit|Disable|Enable|Save|Restore|Delete)/ }),
      ).toHaveCount(0);
      await expect(page.getByRole('form', { name: /Edit link/ })).toHaveCount(
        0,
      );
      await expect(page.getByRole('alert')).toHaveCount(0);
      // The read-only actions remain.
      await expect(
        linkCard(page).getByRole('button', { name: 'Copy short code' }),
      ).toBeVisible();
    }
    expect(requests.length).toBeGreaterThan(0);
    expect(requests.every((request) => request.method() === 'GET')).toBe(true);
  });
});
