import { randomBytes } from 'node:crypto';

import type { APIRequestContext, Locator, Page } from '@playwright/test';

import { analyticsUrl, API, backend, SKIP_DESCRIPTION } from './env';
import { expect, signInToAnalytics, SKIP_SUITE, test } from './fixtures';
import {
  expectNoHashAnywhere,
  expectSecretNowhere,
  leaksOf,
  watchLeaks,
} from './leaks';
import {
  AUDIT,
  createUser,
  freshPassphrase,
  loginStatus,
  mutationHeaders,
  patchRole,
  postReset,
  postUser,
  postUserAction,
  signInAdminApi,
  signInApiAs,
  type Session,
  type TestUser,
} from './users';

/**
 * The Audit Log page in a real browser against the REAL backend (Task
 * 07.0/05). The rows it reads are real ones: this file's `beforeAll`
 * makes them happen on the second backend - sign-ins that succeed and
 * fail (one with markup for a name), a sign-out, refusals of a read-only
 * user, and every `user.*` change of one victim account - and the tests
 * then look for them through the page: by filter, by page, by time range.
 *
 * What is pinned about the content (threat model T-193/T-197/T-203 and
 * requirement 3): argument NAMES only, an opaque target id instead of the
 * username, presence-only source, hostile text inert - and none of the
 * passwords this file used, nor any digest, anywhere on the page or in an
 * answer.
 *
 * Rows of one second arrive newest first as well (reverse insertion
 * order) since the Task 07.0/05 backend fix; `contract.spec.ts` pins
 * that. Nothing here depends on the order of rows.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const url = analyticsUrl;
const PAGE_PATH = '/admin/audit-log';
const HEADERS = [
  'Time',
  'Console User',
  'Transport',
  'Action',
  'Target Type',
  'Target ID',
  'Result',
  'Source',
  'Fields',
  'Request ID',
];

/** Every parameter the page may ever send to the audit route. */
const DECLARED = [
  'from',
  'to',
  'user',
  'action',
  'result',
  'target_type',
  'target_id',
  'page',
  'page_size',
];

const marker = randomBytes(3).toString('hex');
/** Names typed into the login form by someone who is not a user. */
const HOSTILE_IMG = `<img src=x onerror=alert('al-${marker}')>`;
const HOSTILE_SCRIPT = `"><script>document.title='al-${marker}'</script>`;

let newContext: () => Promise<APIRequestContext>;
let admin: Session;
let reader: TestUser;
let victim: TestUser;
/** Opaque audit target id of {@link victim}. */
let victimId = '';
/** Every password this file used: none may appear anywhere. */
const secrets: string[] = [];

interface Row {
  occurred_at: number;
  console_user: string;
  transport: string;
  action: string;
  target_type?: string;
  target_id?: string;
  result: string;
  request_id?: string;
  fields: string[];
  source_present: boolean;
}

interface AuditPage {
  items: Row[];
  total: number;
  page: number;
  page_size: number;
}

async function readAudit(query: string): Promise<AuditPage> {
  const response = await admin.api.get(url(`${AUDIT}${query}`));
  expect(response.status(), `audit-log${query}`).toBe(200);
  return (await response.json()) as AuditPage;
}

async function createdTargets(): Promise<Set<string>> {
  const body = await readAudit('?action=user.create&result=ok&page_size=500');
  return new Set(body.items.map((row) => row.target_id ?? ''));
}

test.beforeAll(async ({ playwright }) => {
  if (SKIP_SUITE()) {
    return;
  }
  newContext = () => playwright.request.newContext();
  admin = await signInAdminApi(newContext, url);

  reader = await createUser(admin, url, 'al-reader');
  // The victim's opaque id is the one target `user.create` gained.
  const before = await createdTargets();
  victim = await createUser(admin, url, 'al-victim');
  const gained = [...(await createdTargets())].filter((id) => !before.has(id));
  expect(gained).toHaveLength(1);
  victimId = gained[0] ?? '';

  // Sign-ins that fail, two of them with markup for a name.
  const wrong = freshPassphrase();
  for (const name of [HOSTILE_IMG, HOSTILE_SCRIPT, reader.username]) {
    expect(await loginStatus(newContext, url, name, wrong)).toBe(401);
  }

  // The read-only user: signs in, is refused twice, signs out.
  const theirs = await signInApiAs(
    newContext,
    url,
    reader.username,
    reader.passphrase,
  );
  const refusedEntry = freshPassphrase();
  expect((await theirs.api.get(url(AUDIT))).status()).toBe(403);
  expect(
    (
      await postUser(theirs, url, {
        username: `al-never-${marker}`,
        passphrase: refusedEntry,
        role: 'admin',
      })
    ).status(),
  ).toBe(403);
  expect(
    (
      await theirs.api.post(url(`${API}/auth/logout`), {
        headers: mutationHeaders(theirs),
      })
    ).status(),
  ).toBe(204);
  await theirs.api.dispose();

  // Every change of the victim, each confirmed by the server.
  const next = freshPassphrase();
  for (const response of [
    await postUserAction(admin, url, victim.username, 'disable'),
    await postUserAction(admin, url, victim.username, 'enable'),
    await patchRole(admin, url, victim.username, 'admin'),
    await patchRole(admin, url, victim.username, 'read-only'),
    await postReset(admin, url, victim.username, next),
  ]) {
    expect(response.status()).toBe(200);
  }
  // And one that is refused: the name is taken.
  expect(
    (await postUser(admin, url, { ...victim, passphrase: refusedEntry })).status(),
  ).toBe(409);

  secrets.push(
    reader.passphrase,
    victim.passphrase,
    next,
    wrong,
    refusedEntry,
    backend().passphrase,
  );
});

test.afterAll(async () => {
  await admin.api.dispose();
});

function auditTable(page: Page): Locator {
  return page.getByRole('table', { name: 'Audit log' });
}

function filterBar(page: Page): Locator {
  return page.getByRole('search', { name: 'Audit log filters' });
}

/** One table row as the page shows it. */
interface ShownRow {
  user: string;
  unverified: boolean;
  transport: string;
  action: string;
  targetType: string;
  targetId: string;
  result: string;
  peer: boolean;
  fields: string[];
}

/** Reads the rows on screen, in display order. */
async function shownRows(page: Page): Promise<ShownRow[]> {
  await expect(auditTable(page)).toBeVisible();
  await expect(auditTable(page)).not.toHaveAttribute('aria-busy', 'true');
  return auditTable(page)
    .locator('tbody tr')
    .evaluateAll((rows, headers) => {
      const at = (name: string): number => headers.indexOf(name);
      // The text of a cell without its screen-reader-only explanation.
      const text = (cell: Element | undefined): string => {
        if (cell === undefined) {
          return '';
        }
        const copy = cell.cloneNode(true) as Element;
        copy.querySelectorAll('.sr-only').forEach((node) => {
          node.remove();
        });
        return (copy.textContent ?? '').trim();
      };
      const blank = (value: string): string => (value === '—' ? '' : value);
      return rows.map((row) => {
        const cells = Array.from(row.querySelectorAll('td'));
        const user = text(cells[at('Console User')]);
        return {
          user: blank(user.replace('Unverified name', '').trim()),
          unverified: user.includes('Unverified name'),
          transport: text(cells[at('Transport')]),
          action: text(cells[at('Action')]),
          targetType: blank(text(cells[at('Target Type')])),
          targetId: blank(text(cells[at('Target ID')])),
          result: text(cells[at('Result')]),
          peer: text(cells[at('Source')]) === 'Network peer recorded',
          fields: Array.from(
            cells[at('Fields')]?.querySelectorAll('li') ?? [],
            (item) => (item.textContent ?? '').trim(),
          ),
        };
      });
    }, HEADERS);
}

function matching(rows: readonly ShownRow[], action: string, result: string) {
  return rows.filter((row) => row.action === action && row.result === result);
}

/** Undeclared or repeated parameters seen on audit requests of one test. */
let wireViolations: string[] = [];

test.beforeEach(() => {
  wireViolations = [];
});

test.afterEach(() => {
  expect(wireViolations, 'parameters the audit route does not declare').toEqual(
    [],
  );
});

/** Query strings of the audit requests a page made, oldest first. */
function recordAuditRequests(page: Page): Record<string, string>[] {
  const seen: Record<string, string>[] = [];
  page.on('request', (request) => {
    const sent = new URL(request.url());
    if (sent.pathname !== AUDIT) {
      return;
    }
    const names = [...sent.searchParams.keys()];
    // The route answers `400` to anything else; say which name it was
    // (checked after each test).
    if (new Set(names).size !== names.length) {
      wireViolations.push(`repeated parameter in ${sent.search}`);
    }
    for (const name of names) {
      if (!DECLARED.includes(name)) {
        wireViolations.push(`undeclared parameter ${name} in ${sent.search}`);
      }
    }
    seen.push(Object.fromEntries(sent.searchParams));
  });
  return seen;
}

async function openAudit(page: Page, search = ''): Promise<void> {
  await page.goto(url(`${PAGE_PATH}${search}`));
  await expect(
    page.getByRole('heading', { level: 1, name: 'Audit Log' }),
  ).toBeVisible();
}

test.describe('audit log: what is on record', () => {
  test('sign-in, sign-out and refusals of a user, found by the console-user filter', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    const log = watchLeaks(page);
    await openAudit(page, `?user=${reader.username}`);

    await expect(auditTable(page).getByRole('columnheader')).toHaveText(HEADERS);
    const rows = await shownRows(page);
    expect(rows.every((row) => row.user === reader.username)).toBe(true);
    expect(rows.every((row) => row.transport === 'admin')).toBe(true);

    // The transport's rows: about a session, from a network peer.
    for (const [action, result] of [
      ['login.success', 'success'],
      ['login.failure', 'failure'],
      ['logout', 'success'],
    ] as const) {
      const found = matching(rows, action, result);
      expect(found.length, `${action} rows`).toBeGreaterThan(0);
      for (const row of found) {
        expect(row).toMatchObject({
          targetType: 'session',
          targetId: '',
          peer: true,
          fields: [],
        });
      }
    }
    // Only the failed attempt is marked: that name was merely typed.
    expect(
      rows.filter((row) => row.unverified).map((row) => row.action),
    ).toEqual(matching(rows, 'login.failure', 'failure').map((row) => row.action));

    // Permission denied, twice: the read of this log, and a change.
    expect(matching(rows, 'audit.read', 'not_authorized')).toEqual([
      expect.objectContaining({ targetType: 'audit_log', fields: [] }),
    ]);
    expect(matching(rows, 'user.create', 'not_authorized')).toEqual([
      expect.objectContaining({
        // What was sent, by NAME: no username, no value, no target.
        fields: ['password', 'role'],
        targetId: '',
        targetType: '',
        peer: false,
      }),
    ]);

    for (const secret of secrets) {
      await expectSecretNowhere(page, log, secret);
    }
    await expectNoHashAnywhere(page, log);
  });

  test('every user.* change of one account, found by its opaque target id - never by its name', async ({
    page,
  }) => {
    const { username } = backend();
    await signInToAnalytics(page);
    const log = watchLeaks(page);
    await openAudit(page, `?target_id=${victimId}`);

    const rows = await shownRows(page);
    expect(
      rows
        .map((row) => `${row.action} ${row.result} [${row.fields.join(',')}]`)
        .sort(),
    ).toEqual(
      [
        'user.create ok [password,role]',
        'user.disable ok []',
        'user.enable ok []',
        'user.reset_password ok [password]',
        'user.set_role ok [role]',
        'user.set_role ok [role]',
      ].sort(),
    );
    for (const row of rows) {
      expect(row).toMatchObject({
        user: username,
        unverified: false,
        transport: 'admin',
        targetId: victimId,
        targetType: '',
        peer: false,
      });
    }
    // The target is the opaque id: the account's name is not in the log.
    expect(victimId).toMatch(/^[0-9a-f]{32}$/);
    expect(victimId).not.toContain(victim.username);
    await expect(page.getByRole('main')).not.toContainText(victim.username);
    expect(
      (await readAudit(`?user=${victim.username}`)).total,
      'the victim itself did nothing',
    ).toBe(0);

    // A refused change is on record too, by its result.
    await openAudit(page, '?action=user.create&result=slug_conflict');
    const refused = await shownRows(page);
    expect(refused.length).toBeGreaterThan(0);
    for (const row of refused) {
      expect(row).toMatchObject({
        action: 'user.create',
        result: 'slug_conflict',
        fields: ['password', 'role'],
        targetId: '',
      });
    }

    for (const secret of secrets) {
      await expectSecretNowhere(page, log, secret);
    }
    await expectNoHashAnywhere(page, log);
    // The answers themselves, read directly: the same.
    for (const query of [
      `?target_id=${victimId}`,
      `?user=${reader.username}`,
      '?action=login.failure&page_size=500',
      '?page_size=500',
    ]) {
      expect(leaksOf(await readAudit(query), secrets), query).toEqual([]);
    }
  });

  test('a hostile name from a failed sign-in is shown as inert text, marked unverified', async ({
    page,
    problems,
  }) => {
    const dialogs: string[] = [];
    page.on('dialog', (dialog) => {
      dialogs.push(dialog.message());
      void dialog.dismiss();
    });
    await signInToAnalytics(page);
    const title = await page.title();
    await openAudit(page, '?action=login.failure&page_size=500');

    const rows = await shownRows(page);
    for (const name of [HOSTILE_IMG, HOSTILE_SCRIPT]) {
      const found = rows.filter((row) => row.user === name);
      expect(found, name).toHaveLength(1);
      expect(found[0]).toMatchObject({
        unverified: true,
        action: 'login.failure',
        result: 'failure',
        peer: true,
      });
      // The characters themselves are on screen, as text.
      await expect(auditTable(page).getByText(name, { exact: true })).toBeVisible();
    }
    // Every failed sign-in is marked, whoever's name was typed.
    expect(rows.every((row) => row.unverified)).toBe(true);

    // Nothing of it became markup, ran, or tripped the CSP.
    await expect(
      auditTable(page).locator('img, script, iframe, object, embed, a'),
    ).toHaveCount(0);
    await expect(page.locator('img[src="x"]')).toHaveCount(0);
    expect(await page.title()).toBe(title);
    expect(dialogs).toEqual([]);
    expect(problems.cspViolations).toEqual([]);
    expect(problems.pageErrors).toEqual([]);
    expect(problems.consoleErrors).toEqual([]);

    // The same holds for the name as a filter value in the address.
    await openAudit(
      page,
      `?action=login.failure&user=${encodeURIComponent(HOSTILE_IMG)}`,
    );
    const filtered = await shownRows(page);
    expect(filtered.map((row) => row.user)).toEqual([HOSTILE_IMG]);
    await expect(
      filterBar(page).getByLabel('Console user', { exact: true }),
    ).toHaveValue(HOSTILE_IMG);
    await expect(page.locator('img[src="x"]')).toHaveCount(0);
    expect(dialogs).toEqual([]);
    expect(problems.cspViolations).toEqual([]);
  });
});

test.describe('audit log: filters, paging and time range', () => {
  test('filters are exact, live in the address, and reach the server by their wire names', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    const requests = recordAuditRequests(page);
    await openAudit(page);
    await expect(auditTable(page)).toBeVisible();
    // The default request: the time range and the first page, no sort.
    expect(Object.keys(requests[0] ?? {}).sort()).toEqual([
      'from',
      'page',
      'page_size',
      'to',
    ]);

    const userBox = filterBar(page).getByLabel('Console user', { exact: true });
    const actionBox = filterBar(page).getByLabel('Action', { exact: true });
    const resultBox = filterBar(page).getByLabel('Result', { exact: true });

    await userBox.fill(reader.username);
    await expect
      .poll(() => new URL(page.url()).searchParams.get('user'))
      .toBe(reader.username);
    await expect.poll(() => requests.at(-1)?.user).toBe(reader.username);
    const ofReader = await shownRows(page);
    expect(ofReader.length).toBeGreaterThan(0);
    expect(ofReader.every((row) => row.user === reader.username)).toBe(true);
    // One debounced request for the whole word, not one per character.
    expect(requests).toHaveLength(2);

    await actionBox.fill('login.success');
    await expect.poll(() => requests.at(-1)?.action).toBe('login.success');
    await resultBox.fill('success');
    await expect.poll(() => requests.at(-1)?.result).toBe('success');
    expect(Object.keys(requests.at(-1) ?? {}).sort()).toEqual([
      'action',
      'from',
      'page',
      'page_size',
      'result',
      'to',
      'user',
    ]);
    const narrowed = await shownRows(page);
    expect(narrowed.length).toBeGreaterThan(0);
    expect(
      narrowed.every(
        (row) => row.action === 'login.success' && row.result === 'success',
      ),
    ).toBe(true);
    const search = new URL(page.url()).searchParams;
    expect([search.get('user'), search.get('action'), search.get('result')]).toEqual(
      [reader.username, 'login.success', 'success'],
    );

    // The address IS the state: a reload asks the same question.
    await page.reload();
    await expect(userBox).toHaveValue(reader.username);
    await expect(actionBox).toHaveValue('login.success');
    await expect(resultBox).toHaveValue('success');
    expect(await shownRows(page)).toEqual(narrowed);

    // Exact match: a prefix, or another letter case, matches nothing.
    await actionBox.fill('login');
    await expect(page.getByText('No matching audit entries')).toBeVisible();
    await actionBox.fill('LOGIN.SUCCESS');
    await expect.poll(() => requests.at(-1)?.action).toBe('LOGIN.SUCCESS');
    await expect(page.getByText('No matching audit entries')).toBeVisible();
    await expect(
      page.getByText('Filters match exactly.', { exact: false }),
    ).toBeVisible();

    await page.getByRole('button', { name: 'Clear all filters' }).click();
    await expect
      .poll(() =>
        ['user', 'action', 'result'].map((name) =>
          new URL(page.url()).searchParams.get(name),
        ),
      )
      .toEqual([null, null, null]);
    await expect(auditTable(page)).toBeVisible();
    expect(Object.keys(requests.at(-1) ?? {}).sort()).toEqual([
      'from',
      'page',
      'page_size',
      'to',
    ]);
    // Never a sort: the route would refuse it.
    for (const sent of requests) {
      expect(sent).not.toHaveProperty('sort_by');
      expect(sent).not.toHaveProperty('sort_direction');
    }
  });

  test('a filter value the server would refuse is not sent', async ({ page }) => {
    await signInToAnalytics(page);
    const requests = recordAuditRequests(page);
    await openAudit(page, `?user=${reader.username}`);
    const before = await shownRows(page);
    const sentBefore = requests.length;

    // 129 bytes: one more than the route accepts. (The field stops at
    // 128 characters; two-byte characters get past that.)
    const tooLong = 'é'.repeat(65);
    const userBox = filterBar(page).getByLabel('Console user', { exact: true });
    await userBox.fill(tooLong);
    await expect(filterBar(page).getByText(/^Too long: 130 bytes/)).toBeVisible();
    // The filter that was applied stays applied; nothing was asked.
    expect(new URL(page.url()).searchParams.get('user')).toBe(reader.username);
    expect(await shownRows(page)).toEqual(before);
    expect(requests).toHaveLength(sentBefore);
  });

  test('pages through a filtered list exactly as the server pages it', async ({
    page,
  }) => {
    const query = `user=${reader.username}`;
    const all = await readAudit(`?${query}&page_size=500`);
    expect(all.total).toBeGreaterThan(4);
    const lastPage = Math.ceil(all.total / 2);
    const signature = (row: Pick<Row, 'action' | 'result'>) =>
      `${row.action} ${row.result}`;

    await signInToAnalytics(page);
    const requests = recordAuditRequests(page);
    await openAudit(page, `?${query}&page_size=2`);
    const pager = page.getByRole('navigation', { name: 'Audit log pagination' });

    const shown: string[] = [];
    for (let number = 1; number <= lastPage; number += 1) {
      await expect(pager.getByText(`Page ${String(number)} of ${String(lastPage)}`)).toBeVisible();
      const rows = await shownRows(page);
      // The server's own page, asked for directly: the same rows, in the
      // same order.
      const served = await readAudit(
        `?${query}&page_size=2&page=${String(number)}`,
      );
      expect(rows.map((row) => `${row.action} ${row.result}`)).toEqual(
        served.items.map(signature),
      );
      expect(requests.at(-1)).toMatchObject({
        page: String(number),
        page_size: '2',
        user: reader.username,
      });
      shown.push(...rows.map((row) => `${row.action} ${row.result}`));
      if (number < lastPage) {
        await pager.getByRole('button', { name: 'Next' }).click();
        await expect
          .poll(() => new URL(page.url()).searchParams.get('page'))
          .toBe(String(number + 1));
      }
    }
    // Every row once: nothing skipped, nothing repeated.
    expect(shown.sort()).toEqual(all.items.map(signature).sort());
    await expect(
      page.getByText(
        `Showing ${String(all.total - ((all.total - 1) % 2))}–${String(all.total)} of ${String(all.total)}`,
      ),
    ).toBeVisible();

    // Changing a filter returns to the first page.
    await filterBar(page).getByLabel('Result', { exact: true }).fill('success');
    await expect
      .poll(() => new URL(page.url()).searchParams.get('page'))
      .toBeNull();
    await expect.poll(() => requests.at(-1)?.page).toBe('1');
  });

  test('the time range is sent as two epoch seconds; an old range is empty', async ({
    page,
  }) => {
    await signInToAnalytics(page);
    const requests = recordAuditRequests(page);
    const now = Math.floor(Date.now() / 1000);
    await openAudit(page);
    await expect(auditTable(page)).toBeVisible();
    // The default: the last 24 hours, ending now.
    const first = requests[0] ?? {};
    expect(Number(first.to) - Number(first.from)).toBe(86_400);
    expect(Math.abs(Number(first.to) - now)).toBeLessThan(120);

    await openAudit(page, '?range=custom&from=2021-03-01&to=2021-03-31&tz=utc');
    await expect(page.getByText('No audit entries')).toBeVisible();
    await expect(
      page.getByText('Nothing was recorded in the selected time range.'),
    ).toBeVisible();
    const old = requests.at(-1) ?? {};
    expect(Object.keys(old).sort()).toEqual(['from', 'page', 'page_size', 'to']);
    expect(Number(old.from)).toBe(Date.UTC(2021, 2, 1) / 1000);
    expect(Number(old.to)).toBe(Date.UTC(2021, 3, 1) / 1000 - 1);

    // A range longer than the server allows is shortened, not refused.
    await openAudit(page, '?range=custom&from=2019-01-01&to=2021-03-31&tz=utc');
    await expect(page.getByText('No audit entries')).toBeVisible();
    const long = requests.at(-1) ?? {};
    expect(Number(long.to) - Number(long.from)).toBeLessThanOrEqual(
      366 * 86_400,
    );
    expect(Number(long.to)).toBe(Date.UTC(2021, 3, 1) / 1000 - 1);
  });

  test('the list changes on Refresh, not by itself', async ({ page }) => {
    const name = `al-late-${marker}`;
    await signInToAnalytics(page);
    const requests = recordAuditRequests(page);
    await openAudit(page, `?user=${name}`);
    await expect(page.getByText('No matching audit entries')).toBeVisible();
    const sentBefore = requests.length;

    // Something happens after the page loaded ...
    expect(await loginStatus(newContext, url, name, freshPassphrase())).toBe(
      401,
    );
    expect((await readAudit(`?user=${name}`)).total).toBe(1);
    // ... and the page has not asked again on its own.
    expect(requests).toHaveLength(sentBefore);
    await expect(page.getByText('No matching audit entries')).toBeVisible();

    await page.getByRole('button', { name: 'Refresh' }).click();
    const rows = await shownRows(page);
    expect(rows).toEqual([
      expect.objectContaining({
        user: name,
        unverified: true,
        action: 'login.failure',
      }),
    ]);
    expect(requests).toHaveLength(sentBefore + 1);
  });
});
