import { readFile } from 'node:fs/promises';

import type { Download, Page } from '@playwright/test';

import { DIGEST_RUN, findHashLeaks } from '../src/test/leakScan';
import { API, backend, exportsPublicUrl, exportsSalt, exportsUrl } from './env';
import {
  ADMIN_NAV_LABELS,
  expect,
  READ_ONLY_NAV_LABELS,
  signInToExports,
  SKIP_SUITE,
  test,
} from './fixtures';
import { expectSecretNowhere, watchLeaks } from './leaks';
import { EXPORT_LINKS } from './seed';
import {
  AUDIT,
  createUser,
  expectApiError,
  mutationHeaders,
  recordApiRequests,
  signInAdminApi,
  signInApiAs,
  signInAs,
  type Session,
} from './users';

/**
 * Exports, settings and their audit trail against the REAL server
 * (Task 08.0), on a backend of their own (the sixth; see
 * `global-setup.ts`): its links are `EXPORT_LINKS`, its click events are
 * the redirects this file sends to its public listener, and its audit log
 * holds this file's rows only.
 *
 * Files are saved by the browser from a `Blob` (there is no download
 * route), so the UI tests wait for Playwright's `download` event and read
 * the saved file. Redirects are plain HTTP requests from the test process,
 * never followed. Click events are stored asynchronously: the tests poll
 * the API until it reflects what was sent - no fixed waits.
 *
 * Every test signs in for itself: an export counts against the session's
 * mutation budget (30 per 60 s), and a job can be read only by the
 * session that started it.
 */

test.skip(SKIP_SUITE, 'admin e2e backend unavailable');

const EXPORTS = `${API}/exports`;
const SETTINGS = `${API}/settings`;

/** Columns of an analytics export, in order. */
const ANALYTICS_COLUMNS = [
  'bucket_start',
  'redirects',
  'successful_redirects',
  'failed_redirects',
  'suspicious',
] as const;

/** Columns of a redirect-event export of one link, in order. */
const EVENT_COLUMNS = [
  'event_id',
  'occurred_at',
  'status_code',
  'domain',
  'referrer',
  'user_agent',
] as const;

/** An address sent as `X-Forwarded-For`; it must reach no export. */
const FORWARDED_FOR = '203.0.113.77';

/** User agents that would run as formulas in a spreadsheet. */
const FORMULA_AGENTS = [
  '=HYPERLINK("http://evil.example","click")',
  '+1+1',
  '-2+3',
  '@SUM(A1:A9)',
] as const;

interface JobRecord {
  id: string;
  command: string;
  state: string;
  progress: { done: number; total: number };
  result?: { rows: number; data: string; path?: null };
  error?: { code: string; message: string };
}

function sleep(ms: number): Promise<void> {
  return new Promise((done) => setTimeout(done, ms));
}

/** Parses RFC 4180 CSV (quoted cells, doubled quotes, `\n` records). */
function parseCsv(text: string): string[][] {
  const rows: string[][] = [];
  let row: string[] = [];
  let cell = '';
  let quoted = false;
  for (let index = 0; index < text.length; index += 1) {
    const char = text[index];
    if (quoted) {
      if (char === '"' && text[index + 1] === '"') {
        cell += '"';
        index += 1;
      } else if (char === '"') {
        quoted = false;
      } else {
        cell += char;
      }
    } else if (char === '"') {
      quoted = true;
    } else if (char === ',') {
      row.push(cell);
      cell = '';
    } else if (char === '\n') {
      row.push(cell);
      rows.push(row);
      row = [];
      cell = '';
    } else {
      cell += char;
    }
  }
  expect(quoted, 'the CSV ends inside a quoted cell').toBe(false);
  expect(cell, 'the CSV ends with a line break').toBe('');
  expect(row).toEqual([]);
  return rows;
}

/** Sends one request to the public listener, never following a redirect. */
async function hit(
  path: string,
  headers: Record<string, string> = {},
): Promise<number> {
  const response = await fetch(exportsPublicUrl(path), {
    redirect: 'manual',
    headers,
    signal: AbortSignal.timeout(10_000),
  });
  await response.arrayBuffer();
  return response.status;
}

/** Starts an export over HTTP. */
function postExport(session: Session, kind: string, body: unknown) {
  return session.api.post(exportsUrl(`${EXPORTS}/${kind}`), {
    headers: mutationHeaders(session),
    data: body,
  });
}

/** Reads a job until it has ended. */
async function finishedJob(session: Session, id: string): Promise<JobRecord> {
  for (;;) {
    const response = await session.api.get(exportsUrl(`${EXPORTS}/${id}`));
    expect(response.status(), `status of ${id}`).toBe(200);
    const job = (await response.json()) as JobRecord;
    if (job.state !== 'queued' && job.state !== 'running') {
      return job;
    }
    await sleep(50);
  }
}

/** Starts an export over HTTP and waits for its end. */
async function runExport(
  session: Session,
  kind: string,
  body: unknown,
): Promise<JobRecord> {
  const accepted = await postExport(session, kind, body);
  expect(accepted.status(), `POST ${kind}`).toBe(202);
  const ticket = (await accepted.json()) as { id: string; state: string };
  expect(Object.keys(ticket)).toEqual(['id', 'state']);
  expect(ticket.id).toMatch(/^j-\d+$/);
  expect(ticket.state).toBe('queued');
  return finishedJob(session, ticket.id);
}

/** A range that holds everything this run has sent so far. */
function today(): { from: number; to: number } {
  const to = Math.floor(Date.now() / 1000) + 1;
  return { from: to - 86_400, to };
}

/**
 * Waits until the stored events of a link number `count`.
 *
 * @returns The exported events (JSON).
 */
async function eventsOf(
  session: Session,
  slug: string,
  count: number,
): Promise<Record<string, unknown>[]> {
  let rows: Record<string, unknown>[] = [];
  await expect
    .poll(
      async () => {
        const job = await runExport(session, 'redirect-events', {
          format: 'json',
          slug,
          ...today(),
        });
        expect(job.state).toBe('succeeded');
        rows = JSON.parse(job.result?.data ?? '[]') as Record<string, unknown>[];
        return rows.length;
      },
      { timeout: 30_000, intervals: [500, 1_000, 2_000] },
    )
    .toBe(count);
  return rows;
}

/** Redirect attempts of the last 24 hours, as the overview counts them. */
async function redirectsStored(session: Session): Promise<number> {
  const range = today();
  const overview = await session.api.get(
    exportsUrl(
      `${API}/analytics/overview?from=${String(range.from)}` +
        `&to=${String(range.to)}&bucket=day&timezone=UTC`,
    ),
  );
  expect(overview.status()).toBe(200);
  const { totals } = (await overview.json()) as {
    totals: { redirects: number };
  };
  return totals.redirects;
}

/** The text of a file the browser saved. */
async function savedText(download: Download): Promise<string> {
  const path = await download.path();
  return readFile(path, 'utf8');
}

/** Opens the Exports page of a signed-in session. */
async function openExportsPage(page: Page): Promise<void> {
  await page
    .getByRole('navigation', { name: 'Main navigation' })
    .getByRole('link', { name: 'Exports' })
    .click();
  await expect(
    page.getByRole('heading', { level: 1, name: 'Exports' }),
  ).toBeVisible();
}

/** Clicks a start button and returns the file the browser then saves. */
async function startAndSave(page: Page, button: string): Promise<Download> {
  const saved = page.waitForEvent('download');
  await page.getByRole('button', { name: button, exact: true }).click();
  return saved;
}

// The traffic the first tests compare exports with. Sent once; the worker
// stores it asynchronously, so `beforeAll` also waits until it is all there.
const A_HITS = 4;
const B_HITS = 2;
const UNKNOWN_HITS = 1;
const OFF_HITS = 1;

test.beforeAll(async ({ playwright }) => {
  test.setTimeout(90_000);
  const admin = await signInAdminApi(
    () => playwright.request.newContext(),
    exportsUrl,
  );
  try {
    // Once per run: a worker restarted after a failed test runs this
    // hook again, and must not send the traffic a second time.
    const before = await runExport(admin, 'redirect-events', {
      format: 'json',
      slug: 'exp-a',
      ...today(),
    });
    if (before.result?.rows === 0) {
      for (let index = 0; index < A_HITS; index += 1) {
        expect(
          await hit(index % 2 === 0 ? '/exp-a' : '/r/exp-a', {
            Referer: 'https://news.example/story?token=abc#frag',
            'User-Agent': 'Export-Agent/1.0',
            'X-Forwarded-For': FORWARDED_FOR,
          }),
        ).toBeLessThan(400);
      }
      for (let index = 0; index < B_HITS; index += 1) {
        expect(await hit('/exp-b', { 'User-Agent': 'Export-Agent/2.0' })).toBeLessThan(
          400,
        );
      }
      expect(await hit('/exp-unknown')).toBe(404);
      expect(await hit('/exp-off')).toBeGreaterThanOrEqual(400);
      for (const agent of FORMULA_AGENTS) {
        expect(await hit('/exp-formula', { 'User-Agent': agent })).toBeLessThan(400);
      }
    }
    await eventsOf(admin, 'exp-a', A_HITS);
    await eventsOf(admin, 'exp-b', B_HITS);
    await eventsOf(admin, 'exp-unknown', UNKNOWN_HITS);
    await eventsOf(admin, 'exp-off', OFF_HITS);
    await eventsOf(admin, 'exp-formula', FORMULA_AGENTS.length);
  } finally {
    await admin.api.dispose();
  }
});

test.describe('analytics export', () => {
  test('the dashboard export downloads a CSV that matches the dashboard', async ({
    page,
  }) => {
    await signInToExports(page);
    const total =
      A_HITS + B_HITS + UNKNOWN_HITS + OFF_HITS + FORMULA_AGENTS.length;
    const successful = A_HITS + B_HITS + FORMULA_AGENTS.length;
    const metric = (name: string) =>
      page.getByRole('group', { name, exact: true }).getByTestId('metric-value');
    await expect(metric('Total redirects')).toHaveAttribute('title', String(total));
    await expect(metric('Successful redirects')).toHaveAttribute(
      'title',
      String(successful),
    );

    await page.getByRole('button', { name: 'Export analytics…' }).click();
    const dialog = page.getByRole('dialog', { name: 'Export data' });
    await expect(dialog.getByTestId('export-scope')).toHaveText(
      'Date range: Last 24 hours, one row per hour',
    );
    const submitted = page.waitForRequest(
      (request) =>
        request.method() === 'POST' &&
        new URL(request.url()).pathname === `${EXPORTS}/analytics`,
    );
    const download = await startAndSave(page, 'Start export');
    const sent = (await submitted).postDataJSON() as Record<string, unknown>;
    expect(Object.keys(sent).sort()).toEqual(['bucket', 'format', 'from', 'to']);
    expect(sent.format).toBe('csv');
    expect(sent.bucket).toBe('hour');

    // The file name is built by the console; the content is the server's.
    expect(download.suggestedFilename()).toMatch(
      /^url-shortener-analytics-\d{8}-\d{6}Z\.csv$/,
    );
    await expect(dialog.getByTestId('export-status')).toContainText(
      `Saved as ${download.suggestedFilename()}`,
    );
    const rows = parseCsv(await savedText(download));
    expect(rows[0]).toEqual([...ANALYTICS_COLUMNS]);
    const data = rows.slice(1).map((row) => row.map(Number));
    expect(data.length).toBeGreaterThan(0);
    for (const row of data) {
      expect(row).toHaveLength(ANALYTICS_COLUMNS.length);
      expect(row.every((cell) => Number.isSafeInteger(cell) && cell >= 0)).toBe(
        true,
      );
      // Hour buckets, and the parts add up.
      expect((row[0] ?? 1) % 3600).toBe(0);
      expect((row[2] ?? 0) + (row[3] ?? 0)).toBe(row[1]);
    }
    const sum = (column: number) =>
      data.reduce((acc, row) => acc + (row[column] ?? 0), 0);
    // The same numbers as the dashboard shows for the same range ...
    expect(sum(1)).toBe(total);
    expect(sum(2)).toBe(successful);
    expect(sum(3)).toBe(total - successful);
    // ... and as the overview route answers for exactly the range sent.
    const overview = await page.request.get(
      exportsUrl(
        `${API}/analytics/overview?from=${String(sent.from)}&to=${String(sent.to)}` +
          '&bucket=hour&timezone=UTC',
      ),
    );
    expect(overview.status()).toBe(200);
    const { totals, series } = (await overview.json()) as {
      totals: Record<string, number>;
      series: { redirects: { bucket_start: number; count: number }[] };
    };
    expect(sum(1)).toBe(totals.redirects);
    expect(sum(2)).toBe(totals.successful_redirects);
    expect(sum(3)).toBe(totals.failed_redirects);
    expect(data.map((row) => [row[0], row[1]])).toEqual(
      series.redirects
        .filter((point) => point.count > 0)
        .map((point) => [point.bucket_start, point.count]),
    );
  });

  test('a JSON export of one link parses and holds that link only', async ({
    page,
  }) => {
    await signInToExports(page);
    await openExportsPage(page);
    await page.getByLabel('Format').selectOption('json');
    await page.getByLabel('Link (optional)').fill('exp-a');
    const download = await startAndSave(page, 'Start export');

    expect(download.suggestedFilename()).toMatch(/\.json$/);
    const rows = JSON.parse(await savedText(download)) as Record<string, number>[];
    expect(rows.length).toBeGreaterThan(0);
    for (const row of rows) {
      expect(Object.keys(row)).toEqual([...ANALYTICS_COLUMNS]);
    }
    expect(rows.reduce((acc, row) => acc + (row.redirects ?? 0), 0)).toBe(A_HITS);
    await expect(page.getByTestId('export-status')).toContainText(
      /Export finished: \d+ rows?/,
    );
  });

  test('a double click starts one job', async ({ page }) => {
    await signInToExports(page);
    await openExportsPage(page);
    const requests = recordApiRequests(page);
    const saved = page.waitForEvent('download');
    await page.getByRole('button', { name: 'Start export' }).dblclick();
    await saved;
    await expect(page.getByTestId('export-status')).toContainText(
      'Export finished',
    );

    expect(
      requests.filter((request) => request.method() === 'POST'),
    ).toHaveLength(1);
    // Nothing is polled once the job has ended.
    const reads = requests.length;
    await sleep(2_000);
    expect(requests).toHaveLength(reads);
  });

  // Regression (fixed): `export.analytics` used to count every event of a
  // bucket that overlaps the range, also those before `from` / after `to`,
  // while `analytics.overview` counts only the events inside the range — with
  // two redirects of one link in the same hour and `from` between them the
  // overview said 1 and the export row said 2. The per-bucket read is now
  // clamped to [from, to+1) (the same bound the overview uses), so the export
  // equals the live read.
  test('an export counts only the events inside the range, like the overview', async ({
    playwright,
  }) => {
    const admin = await signInAdminApi(
      () => playwright.request.newContext(),
      exportsUrl,
    );
    try {
      expect(await hit('/exp-edge')).toBeLessThan(400);
      await eventsOf(admin, 'exp-edge', 1);
      await sleep(2_100);
      const from = Math.floor(Date.now() / 1000);
      await sleep(1_100);
      expect(await hit('/exp-edge')).toBeLessThan(400);
      await eventsOf(admin, 'exp-edge', 2);
      const to = Math.floor(Date.now() / 1000) + 1;

      const job = await runExport(admin, 'analytics', {
        format: 'json',
        from,
        to,
        bucket: 'hour',
        slug: 'exp-edge',
      });
      const rows = JSON.parse(job.result?.data ?? '[]') as { redirects: number }[];
      expect(rows.reduce((acc, row) => acc + row.redirects, 0)).toBe(1);
    } finally {
      await admin.api.dispose();
    }
  });
});

test.describe('URL-pair export', () => {
  const active = EXPORT_LINKS.filter((link) => link.status === 'active');

  test('the URL pairs page exports the active links as CSV', async ({ page }) => {
    await signInToExports(page);
    await page.goto(exportsUrl('/admin/url-pairs'));
    await page.getByRole('button', { name: 'Export URL pairs…' }).click();
    const dialog = page.getByRole('dialog', { name: 'Export data' });
    await expect(dialog.getByTestId('export-scope')).toHaveText(
      'Links: all active links',
    );
    const download = await startAndSave(page, 'Start export');

    expect(download.suggestedFilename()).toMatch(
      /^url-shortener-url-pairs-\d{8}-\d{6}Z\.csv$/,
    );
    const rows = parseCsv(await savedText(download));
    expect(rows[0]).toEqual(['full_url', 'slug']);
    // Every active link, each once; a comma in a URL survives the quoting.
    expect(
      rows
        .slice(1)
        .map(([url, slug]) => `${slug ?? ''} ${url ?? ''}`)
        .sort(),
    ).toEqual(active.map((link) => `${link.slug} ${link.url}`).sort());
    await expect(dialog.getByTestId('export-status')).toContainText(
      `Export finished: ${String(active.length)} rows`,
    );
  });

  test('the list filters are exported, as NDJSON with every link setting', async ({
    page,
  }) => {
    await signInToExports(page);
    await page.goto(exportsUrl('/admin/url-pairs?tag=export'));
    await page.getByRole('button', { name: 'Export URL pairs…' }).click();
    const dialog = page.getByRole('dialog', { name: 'Export data' });
    await expect(dialog.getByTestId('export-scope')).toContainText('tag: export');
    await dialog.getByLabel('Format').selectOption('ndjson');
    const download = await startAndSave(page, 'Start export');

    expect(download.suggestedFilename()).toMatch(/\.ndjson$/);
    const lines = (await savedText(download)).split('\n').filter(Boolean);
    const links = lines.map(
      (line) => JSON.parse(line) as Record<string, unknown>,
    );
    const tagged = active.filter((link) => link.tags.includes('export'));
    expect(links.map((link) => link.slug).sort()).toEqual(
      tagged.map((link) => link.slug).sort(),
    );
    for (const link of links) {
      const seeded = tagged.find((candidate) => candidate.slug === link.slug);
      expect(link.target_url).toBe(seeded?.url);
      expect(link.tags).toEqual(seeded?.tags);
      // A link, not a visitor: no statistics, no identifiers.
      expect(findHashLeaks(link)).toEqual([]);
    }
  });
});

test.describe('raw redirect-event export (Admin)', () => {
  test('downloads masked rows with exactly the allowed columns', async ({
    page,
  }) => {
    await signInToExports(page);
    await openExportsPage(page);
    await page.getByLabel('What to export').selectOption('redirect-events');
    await page.getByLabel('Link (optional)').fill('exp-a');
    const download = await startAndSave(page, 'Start export');

    expect(download.suggestedFilename()).toMatch(
      /^url-shortener-redirect-events-\d{8}-\d{6}Z\.csv$/,
    );
    const text = await savedText(download);
    const rows = parseCsv(text);
    expect(rows[0]).toEqual([...EVENT_COLUMNS]);
    expect(rows).toHaveLength(1 + A_HITS);
    for (const row of rows.slice(1)) {
      expect(row).toHaveLength(EVENT_COLUMNS.length);
      const [eventId, occurredAt, status, , referrer, agent] = row;
      expect(eventId).toMatch(/^[A-Za-z0-9]{20}$/);
      expect(Number(occurredAt)).toBeGreaterThan(1_700_000_000);
      expect(Number(status)).toBeGreaterThanOrEqual(300);
      expect(Number(status)).toBeLessThan(400);
      // The referrer is reduced to its origin; the agent is as sent.
      expect(referrer).toBe('https://news.example');
      expect(agent).toBe('Export-Agent/1.0');
    }
    // No hash column or value, no forwarded address, nothing of the
    // referrer's path, query string or fragment.
    expect(text).not.toMatch(/client_id_hash|_hash|ip_|visitor|fingerprint/i);
    expect(DIGEST_RUN.test(text)).toBe(false);
    expect(text).not.toContain(FORWARDED_FOR);
    expect(text).not.toMatch(/token|frag|\/story/);
  });

  test('a dump of all links adds the slug and still no visitor key (JSON)', async ({
    playwright,
  }) => {
    const admin = await signInAdminApi(
      () => playwright.request.newContext(),
      exportsUrl,
    );
    try {
      const job = await runExport(admin, 'redirect-events', {
        format: 'json',
        ...today(),
      });
      expect(job.command).toBe('export.events');
      expect(job.state).toBe('succeeded');
      expect(Object.keys(job.result ?? {})).toEqual(['rows', 'data']);
      const events = JSON.parse(job.result?.data ?? '') as Record<
        string,
        unknown
      >[];
      expect(events).toHaveLength(job.result?.rows ?? -1);
      expect(events.length).toBeGreaterThanOrEqual(
        A_HITS + B_HITS + UNKNOWN_HITS + OFF_HITS + FORMULA_AGENTS.length,
      );
      for (const event of events) {
        expect(Object.keys(event)).toEqual([...EVENT_COLUMNS, 'slug']);
        expect(event).not.toHaveProperty('client_id_hash');
      }
      expect(findHashLeaks(events)).toEqual([]);
      expect(JSON.stringify(events)).not.toContain(FORWARDED_FOR);
    } finally {
      await admin.api.dispose();
    }
  });

  test('a cell beginning with = + - or @ is neutralised in the CSV', async ({
    page,
  }) => {
    await signInToExports(page);
    await page.goto(exportsUrl('/admin/url-pairs/exp-formula'));
    await page.getByRole('button', { name: 'Export this link…' }).click();
    const dialog = page.getByRole('dialog', { name: 'Export data' });
    await dialog.getByLabel('What to export').selectOption('redirect-events');
    await expect(dialog.getByTestId('export-scope')).toContainText(
      'Link: exp-formula',
    );
    const download = await startAndSave(page, 'Start export');

    const text = await savedText(download);
    const rows = parseCsv(text).slice(1);
    const agents = rows.map((row) => row[5] ?? '');
    // Each agent arrives with a leading apostrophe, otherwise untouched.
    expect([...agents].sort()).toEqual(
      FORMULA_AGENTS.map((agent) => `'${agent}`).sort(),
    );
    // No cell of the file can start a formula.
    for (const row of rows) {
      for (const cell of row) {
        expect(cell).not.toMatch(/^[=+\-@\t\r]/);
      }
    }
    // The quoting is RFC 4180 on top: quotes doubled inside a quoted cell.
    expect(text).toContain(
      `"'=HYPERLINK(""http://evil.example"",""click"")"`,
    );
  });

  test('an over-cap export shows the explicit error and saves nothing', async ({
    page,
    playwright,
  }) => {
    test.setTimeout(240_000);
    // 512 bytes of user agent per event: about 2,000 events exceed the
    // 1 MiB result cap as JSON.
    const agent = `Big-Agent/1.0 ${'x'.repeat(498)}`;
    const count = 2_100;
    const lanes = 16;
    let sent = 0;
    const admin = await signInAdminApi(
      () => playwright.request.newContext(),
      exportsUrl,
    );
    const stored = await redirectsStored(admin);
    await Promise.all(
      Array.from({ length: lanes }, async () => {
        while (sent < count) {
          sent += 1;
          expect(await hit('/exp-big', { 'User-Agent': agent })).toBeLessThan(400);
        }
      }),
    );
    try {
      // Stored asynchronously: wait (with reads, which the mutation budget
      // does not count) until the overview has them all.
      await expect
        .poll(
          async () => (await redirectsStored(admin)) - stored,
          { timeout: 120_000, intervals: [500, 1_000, 2_000] },
        )
        .toBe(count);

      // The contract: the job fails as a whole, with no result at all.
      const job = await runExport(admin, 'redirect-events', {
        format: 'json',
        slug: 'exp-big',
        ...today(),
      });
      expect(job.state).toBe('failed');
      expect(job.error).toEqual({
        code: 'invalid_field',
        message: 'result too large; narrow the range/filter',
      });
      expect(job).not.toHaveProperty('result');
    } finally {
      await admin.api.dispose();
    }

    // The console: the explicit error, what to do, and no file.
    await signInToExports(page);
    await openExportsPage(page);
    let downloads = 0;
    page.on('download', () => {
      downloads += 1;
    });
    await page.getByLabel('What to export').selectOption('redirect-events');
    await page.getByLabel('Format').selectOption('json');
    await page.getByLabel('Link (optional)').fill('exp-big');
    await page.getByRole('button', { name: 'Start export' }).click();

    const alert = page.getByRole('alert');
    await expect(alert).toContainText('Export too large', { timeout: 30_000 });
    await expect(alert).toContainText('there is no partial file');
    await expect(alert).toContainText(
      'Choose a shorter date range, or export one link.',
    );
    await expect(alert).toContainText('result too large; narrow the range/filter');
    await expect(page.getByRole('button', { name: 'Save again' })).toHaveCount(0);
    await expect(
      page.getByRole('button', { name: 'Export again' }),
    ).toBeVisible();
    expect(downloads).toBe(0);

    // Narrowed to another link, the same export goes through.
    await page.getByLabel('Link (optional)').fill('exp-b');
    const download = await startAndSave(page, 'Export again');
    expect(JSON.parse(await savedText(download))).toHaveLength(B_HITS);
  });

  test('a range over 366 days is refused when it is asked for', async ({
    playwright,
  }) => {
    const admin = await signInAdminApi(
      () => playwright.request.newContext(),
      exportsUrl,
    );
    try {
      const refused = await postExport(admin, 'redirect-events', {
        format: 'csv',
        from: 0,
        to: 367 * 86_400,
      });
      expect(await expectApiError(refused, 400, 'invalid_request')).toBe(
        'range exceeds 366 days',
      );
      // No server file, ever: a `path` is refused as well.
      const path = await postExport(admin, 'analytics', {
        format: 'csv',
        path: '/tmp/export.csv',
      });
      expect(await expectApiError(path, 400, 'invalid_request')).toBe(
        'path argument is not supported',
      );
    } finally {
      await admin.api.dispose();
    }
  });
});

test.describe('read-only user', () => {
  test('exports aggregates, sees no raw-event control, and is refused 403', async ({
    page,
    playwright,
  }) => {
    const admin = await signInAdminApi(
      () => playwright.request.newContext(),
      exportsUrl,
    );
    const reader = await createUser(admin, exportsUrl, 'ex-reader');
    await admin.api.dispose();

    await signInAs(page, exportsUrl, reader);
    const requests = recordApiRequests(page);
    await expect(
      page
        .getByRole('navigation', { name: 'Main navigation' })
        .getByRole('link'),
    ).toHaveText([...READ_ONLY_NAV_LABELS]);

    // The Exports page: two types, and not a word about raw events.
    await openExportsPage(page);
    await expect(page.getByLabel('What to export').locator('option')).toHaveText([
      'Analytics (aggregate counts)',
      'URL pairs',
    ]);
    await expect(page.getByRole('main')).not.toContainText('raw, masked');

    // An aggregate export works for this role.
    const download = await startAndSave(page, 'Start export');
    const rows = parseCsv(await savedText(download));
    expect(rows[0]).toEqual([...ANALYTICS_COLUMNS]);
    expect(rows.length).toBeGreaterThan(1);

    // A link's page: the dialog offers the aggregate type alone.
    await page.goto(exportsUrl('/admin/url-pairs/exp-a'));
    await page.getByRole('button', { name: 'Export this link…' }).click();
    const dialog = page.getByRole('dialog', { name: 'Export data' });
    await expect(dialog).toContainText('Analytics (aggregate counts).');
    await expect(dialog.getByLabel('What to export')).toHaveCount(0);
    await expect(dialog).not.toContainText(/Redirect events/);
    await dialog.getByRole('button', { name: 'Cancel' }).click();

    // The console never asked for a raw export in this session ...
    expect(
      requests.filter((request) =>
        new URL(request.url()).pathname.endsWith('/exports/redirect-events'),
      ),
    ).toEqual([]);

    // ... and asking directly, with the session's own cookie and CSRF
    // token, is refused by the server.
    const me = await page.request.get(exportsUrl(`${API}/auth/me`));
    const { csrf_token: csrf, permissions } = (await me.json()) as {
      csrf_token: string;
      permissions: string[];
    };
    expect(permissions).toEqual([
      'analytics:read',
      'url_pairs:read',
      'settings:read',
      'exports:create_aggregate',
    ]);
    const direct = await page.request.post(
      exportsUrl(`${EXPORTS}/redirect-events`),
      {
        headers: { 'Content-Type': 'application/json', 'X-CSRF-Token': csrf },
        data: { format: 'csv', slug: 'exp-a' },
      },
    );
    await expectApiError(direct, 403, 'not_authorized');
  });

  test('an Admin sees the Exports entry and all three types', async ({ page }) => {
    await signInToExports(page);
    await expect(
      page
        .getByRole('navigation', { name: 'Main navigation' })
        .getByRole('link'),
    ).toHaveText([...ADMIN_NAV_LABELS]);
    await openExportsPage(page);
    await expect(page.getByLabel('What to export').locator('option')).toHaveText([
      'Analytics (aggregate counts)',
      'URL pairs',
      'Redirect events (raw, masked)',
    ]);
  });
});

test.describe('who may read an export job', () => {
  test("a user cannot read another user's job, nor a raw one as read-only", async ({
    playwright,
  }) => {
    const newContext = () => playwright.request.newContext();
    const admin = await signInAdminApi(newContext, exportsUrl);
    const other = await createUser(admin, exportsUrl, 'ex-other');
    const reader = await signInApiAs(
      newContext,
      exportsUrl,
      other.username,
      other.passphrase,
    );
    try {
      // The Admin's raw-event job, and the reader's aggregate job.
      const raw = await runExport(admin, 'redirect-events', {
        format: 'csv',
        slug: 'exp-a',
        ...today(),
      });
      expect(raw.state).toBe('succeeded');
      const own = await runExport(reader, 'analytics', {
        format: 'csv',
        ...today(),
      });
      expect(own.state).toBe('succeeded');

      // Neither reads the other's: an id you are not entitled to read - owned
      // by another user, or a raw result your role may not read - answers the
      // SAME `404 not_found` as an unknown id (no existence oracle), no body.
      const readerOnRaw = await reader.api.get(exportsUrl(`${EXPORTS}/${raw.id}`));
      await expectApiError(readerOnRaw, 404, 'not_found');
      const adminOnOwn = await admin.api.get(exportsUrl(`${EXPORTS}/${own.id}`));
      await expectApiError(adminOnOwn, 404, 'not_found');
      for (const response of [readerOnRaw, adminOnOwn]) {
        const text = await response.text();
        expect(text).not.toContain('"data"');
        expect(text).not.toContain('event_id');
        expect(text).not.toContain('bucket_start');
      }

      // An id the server never issued.
      const unknown = await reader.api.get(exportsUrl(`${EXPORTS}/j-99999999`));
      expect(await expectApiError(unknown, 404, 'not_found')).toBe(
        'export job not found',
      );
      // The owner still reads its own.
      const again = await admin.api.get(exportsUrl(`${EXPORTS}/${raw.id}`));
      expect(again.status()).toBe(200);
    } finally {
      await reader.api.dispose();
      await admin.api.dispose();
    }
  });

  // Regression (fixed): another user's job id is now answered exactly like an
  // unknown id. The server used to answer `403 not_authorized` for a job owned
  // by another session and `404 not_found` for an unknown id, which told a
  // caller the id existed (ids are sequential: `j-1`, `j-2`, ...). The registry
  // check now collapses every refusal - unknown, foreign principal, or an
  // insufficient role - into one byte-identical `404 not_found`.
  test("another user's job id is answered like an unknown id", async ({
    playwright,
  }) => {
    const newContext = () => playwright.request.newContext();
    const admin = await signInAdminApi(newContext, exportsUrl);
    const other = await createUser(admin, exportsUrl, 'ex-same');
    const reader = await signInApiAs(
      newContext,
      exportsUrl,
      other.username,
      other.passphrase,
    );
    try {
      const job = await runExport(admin, 'analytics', {
        format: 'csv',
        ...today(),
      });
      const foreign = await reader.api.get(exportsUrl(`${EXPORTS}/${job.id}`));
      const unknown = await reader.api.get(exportsUrl(`${EXPORTS}/j-99999999`));
      expect(foreign.status()).toBe(unknown.status());
      const body = (response: { error: { code: string; message: string } }) => [
        response.error.code,
        response.error.message,
      ];
      expect(body(await foreign.json())).toEqual(body(await unknown.json()));
    } finally {
      await reader.api.dispose();
      await admin.api.dispose();
    }
  });

  test('there is no download route, and the POST routes take no GET', async ({
    playwright,
  }) => {
    const admin = await signInAdminApi(
      () => playwright.request.newContext(),
      exportsUrl,
    );
    try {
      const job = await runExport(admin, 'url-pairs', { format: 'csv' });
      expect(job.result?.path ?? null).toBeNull();
      for (const path of [
        `${EXPORTS}/${job.id}/download`,
        `${EXPORTS}/${job.id}/file`,
        `${EXPORTS}/download/${job.id}`,
      ]) {
        const response = await admin.api.get(exportsUrl(path));
        expect(response.status(), path).toBe(404);
      }
      const get = await admin.api.get(exportsUrl(`${EXPORTS}/analytics`));
      expect(get.status()).toBe(405);
    } finally {
      await admin.api.dispose();
    }
  });

  test('a session can start 30 exports a minute, then is told to wait', async ({
    playwright,
  }) => {
    const admin = await signInAdminApi(
      () => playwright.request.newContext(),
      exportsUrl,
    );
    try {
      const statuses: number[] = [];
      let last = await postExport(admin, 'url-pairs', { format: 'csv' });
      statuses.push(last.status());
      while (last.status() !== 429 && statuses.length < 40) {
        last = await postExport(admin, 'url-pairs', { format: 'csv' });
        statuses.push(last.status());
      }
      // 30 are counted (accepted, or `503 busy` when the queue is full);
      // the 31st is over the mutation budget.
      expect(statuses).toHaveLength(31);
      expect(statuses.slice(0, 30).every((s) => s === 202 || s === 503)).toBe(
        true,
      );
      await expectApiError(last, 429, 'rate_limited');
      expect(Number(last.headers()['retry-after'])).toBeGreaterThan(0);
    } finally {
      await admin.api.dispose();
    }
  });
});

test.describe('settings', () => {
  const PRIVACY_KEYS = [
    'identity_retention_days',
    'audit_retention_days',
    'coarse_ip_granularity',
    'fingerprint_provider',
    'tracking_enabled',
    'masking',
  ];

  /** Key names that would mean a secret, a path or an address leaked. */
  const FORBIDDEN_KEY =
    /salt|secret|password|passphrase|token|api_?key|dsn|sqlite_path|key_path|cert|private_key|data_dir|bind|csrf/i;

  function keysOf(value: unknown, into: string[] = []): string[] {
    if (typeof value === 'object' && value !== null) {
      for (const [key, item] of Object.entries(value)) {
        into.push(key);
        keysOf(item, into);
      }
    }
    return into;
  }

  test('the page shows the privacy fields, read-only, and no secret', async ({
    page,
  }) => {
    const log = watchLeaks(page);
    await signInToExports(page);
    const requests = recordApiRequests(page);
    await page
      .getByRole('navigation', { name: 'Main navigation' })
      .getByRole('link', { name: 'Settings' })
      .click();
    await expect(
      page.getByRole('heading', { level: 1, name: 'Settings' }),
    ).toBeVisible();

    const setting = (field: string) => page.getByTestId(`setting-${field}`);
    await expect(setting('tracking_enabled')).toHaveText(
      'Off: no fingerprints or visitor profiles are collected',
    );
    await expect(setting('fingerprint_provider')).toHaveText(
      'None (no fingerprint is collected)',
    );
    await expect(setting('masking')).toContainText('Coarse for every role');
    await expect(setting('coarse_ip_granularity')).toContainText(
      'A full address is never stored or shown.',
    );
    await expect(setting('identity_retention_days')).toHaveText('90 days');
    await expect(setting('audit_retention_days')).toHaveText('365 days');
    await expect(setting('backend.metadata')).toContainText('sqlite');
    await expect(setting('read_only')).toContainText('Admin');
    await expect(setting('base_domain')).toHaveText(exportsPublicUrl(''));

    // The privacy notice, with the exact-count statement.
    const notice = page.getByRole('complementary', { name: 'Privacy notice' });
    await expect(notice).toContainText('counts are exact');
    await expect(notice).toContainText('What exports contain');

    // Read-only: nothing to edit, and one GET of the settings.
    const main = page.getByRole('main');
    await expect(main.locator('input, select, textarea, form')).toHaveCount(0);
    await expect(main.getByRole('button')).toHaveText(['Refresh']);
    expect(requests.map((request) => request.method())).toEqual(['GET']);
    expect(new URL(requests[0]?.url() ?? '').pathname).toBe(SETTINGS);

    // No secret: not the salt, not the admin's sign-in secret, no digest.
    await expectSecretNowhere(page, log, exportsSalt());
    await expectSecretNowhere(page, log, backend().passphrase);
    const html = await main.innerHTML();
    expect(DIGEST_RUN.test(html)).toBe(false);
    expect(html).not.toMatch(/admin-data|links\.sqlite3|storage\.yaml/);
  });

  test('the API answer is the allowlist: privacy keys, and no secret-like key', async ({
    playwright,
  }) => {
    const newContext = () => playwright.request.newContext();
    const admin = await signInAdminApi(newContext, exportsUrl);
    const user = await createUser(admin, exportsUrl, 'ex-settings');
    const reader = await signInApiAs(
      newContext,
      exportsUrl,
      user.username,
      user.passphrase,
    );
    try {
      for (const [session, readOnly] of [
        [admin, false],
        [reader, true],
      ] as const) {
        const response = await session.api.get(exportsUrl(SETTINGS));
        expect(response.status()).toBe(200);
        expect(response.headers()['cache-control']).toBe('no-store');
        const text = await response.text();
        const body = JSON.parse(text) as Record<string, unknown>;
        expect(Object.keys(body)).toEqual([
          'version',
          'backend',
          'persistent',
          'read_only',
          'shortener',
          'privacy',
        ]);
        expect(body.read_only).toBe(readOnly);
        expect(Object.keys(body.privacy as object)).toEqual(PRIVACY_KEYS);
        expect(body.privacy).toMatchObject({
          coarse_ip_granularity: 'ipv4_24_ipv6_48',
          masking: 'coarse',
          tracking_enabled: false,
        });
        // No key that names a secret, a storage path or an address ...
        expect(keysOf(body).filter((key) => FORBIDDEN_KEY.test(key))).toEqual([]);
        // ... and no such value: the salt, the admin's secret, a digest,
        // the data directory, the storage file or its config.
        expect(text).not.toContain(exportsSalt());
        expect(text).not.toContain(backend().passphrase);
        expect(findHashLeaks(body)).toEqual([]);
        expect(text).not.toMatch(/admin-data|sqlite3|storage\.yaml|admin-e2e-/);
      }
      // There is nothing to write settings with.
      const write = await admin.api.post(exportsUrl(SETTINGS), {
        headers: mutationHeaders(admin),
        data: { privacy: { tracking_enabled: true } },
      });
      expect(write.status()).toBe(405);
    } finally {
      await reader.api.dispose();
      await admin.api.dispose();
    }
  });
});

test.describe('audit log', () => {
  test('shows the export request, completion and retrieval, without values', async ({
    page,
  }) => {
    await signInToExports(page);
    // One raw-event export of one link, from the console (this session's
    // first export, so its retrieval row is not folded into an earlier one).
    await openExportsPage(page);
    await page.getByLabel('What to export').selectOption('redirect-events');
    await page.getByLabel('Link (optional)').fill('exp-b');
    const submitted = page.waitForRequest(
      (request) =>
        request.method() === 'POST' &&
        new URL(request.url()).pathname === `${EXPORTS}/redirect-events`,
    );
    const download = await startAndSave(page, 'Start export');
    const sent = (await submitted).postDataJSON() as {
      from: number;
      to: number;
    };
    expect(parseCsv(await savedText(download))).toHaveLength(1 + B_HITS);
    const username = backend().username;

    // What the API holds for this user's export rows, newest first.
    const answer = await page.request.get(
      exportsUrl(`${AUDIT}?user=${username}&target_type=export&page_size=500`),
    );
    expect(answer.status()).toBe(200);
    const text = await answer.text();
    const { items } = JSON.parse(text) as {
      items: {
        action: string;
        result: string;
        target_id?: string;
        fields: string[];
      }[];
    };
    const request = items.find((item) => item.action === 'export.events');
    expect(request).toMatchObject({
      result: 'ok',
      fields: ['format', 'from', 'slug', 'to'],
    });
    expect(request?.target_id).toMatch(/^j-\d+$/);
    expect(items.some((item) => item.action === 'export.events.completed')).toBe(
      true,
    );
    expect(
      items.find(
        (item) =>
          item.action === 'export.result.read' &&
          item.target_id === request?.target_id,
      ),
    ).toMatchObject({ result: 'ok', fields: [] });
    // Names only: not the link, not the range, not the format, no row.
    // (`to` is "now", which is also when the rows were written.)
    for (const value of [
      'exp-b',
      String(sent.from),
      'csv',
      'Export-Agent',
      'event_id',
    ]) {
      expect(text, `the audit rows hold "${value}"`).not.toContain(value);
    }
    expect(findHashLeaks(JSON.parse(text))).toEqual([]);

    // The same on the Audit Log page.
    await page.goto(
      exportsUrl(`/admin/audit-log?user=${username}&target_type=export`),
    );
    const table = page.getByRole('table', { name: 'Audit log' });
    await expect(table).toBeVisible();
    const row = (action: string) =>
      table.getByRole('row').filter({
        has: page.getByRole('cell', { name: action, exact: true }),
      });
    await expect(row('export.events').first()).toContainText(
      /format\s*from\s*slug\s*to/,
    );
    await expect(row('export.events').first()).toContainText(
      request?.target_id ?? 'j-',
    );
    await expect(row('export.events.completed').first()).toContainText('ok');
    await expect(row('export.result.read').first()).toContainText('ok');
    const shown = await table.innerText();
    for (const value of ['exp-b', String(sent.from), 'csv']) {
      expect(shown, `the audit page shows "${value}"`).not.toContain(value);
    }
  });

  test('a refused raw-event request of a read-only user is recorded too', async ({
    playwright,
  }) => {
    const newContext = () => playwright.request.newContext();
    const admin = await signInAdminApi(newContext, exportsUrl);
    const user = await createUser(admin, exportsUrl, 'ex-audit');
    const reader = await signInApiAs(
      newContext,
      exportsUrl,
      user.username,
      user.passphrase,
    );
    try {
      const refused = await postExport(reader, 'redirect-events', {
        format: 'json',
        slug: 'exp-a',
      });
      await expectApiError(refused, 403, 'not_authorized');

      const answer = await admin.api.get(
        exportsUrl(`${AUDIT}?user=${user.username}&action=export.events`),
      );
      const { items } = (await answer.json()) as {
        items: { result: string; fields: string[]; target_id?: string }[];
      };
      expect(items).toHaveLength(1);
      expect(items[0]?.result).toBe('not_authorized');
      expect(items[0]?.fields).toEqual(['format', 'slug']);
      expect(items[0]).not.toHaveProperty('target_id');
    } finally {
      await reader.api.dispose();
      await admin.api.dispose();
    }
  });
});
