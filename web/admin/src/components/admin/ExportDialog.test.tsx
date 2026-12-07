import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { afterEach, beforeEach, describe, expect, it } from 'vitest';

import { createQueryClient } from '../../app/providers';
import { OBJECT_URL_LIFETIME_MS } from '../../model/saveTextFile';
import { captureDownloads, type DownloadCapture } from '../../test/downloads';
import {
  MOCK_EXPORT_DATA,
  mockExports,
} from '../../test/msw/exports';
import { apiPath } from '../../test/msw/handlers';
import {
  MOCK_MUTATION_RETRY_AFTER_SECONDS,
  mockBackend,
} from '../../test/msw/mockBackend';
import { server } from '../../test/msw/server';
import { renderApp, type RenderAppOptions } from '../../test/renderApp';

const API = '/admin/api/v1';
const EXPORTS = `${API}/exports`;

/** How long to watch for a request that must NOT come. */
const QUIET_MS = 1_500;

let downloads: DownloadCapture;

beforeEach(() => {
  downloads = captureDownloads();
});

afterEach(() => {
  downloads.restore();
});

function posts(kind = 'analytics') {
  return mockBackend.requestsTo('POST', `${EXPORTS}/${kind}`);
}

/** Every status read (`GET /exports/j-<n>`) the mock saw. */
function statusReads() {
  return mockBackend.requests.filter(
    (entry) =>
      entry.method === 'GET' && /\/exports\/j-\d+$/.test(entry.path),
  );
}

function sleep(ms: number): Promise<void> {
  return new Promise((done) => setTimeout(done, ms));
}

/** Opens the dialog from the dashboard's "Export analytics…" button. */
async function openDialog(options: RenderAppOptions = {}) {
  const user = userEvent.setup();
  const view = renderApp('/admin/dashboard', options);
  await user.click(
    await screen.findByRole('button', { name: 'Export analytics…' }),
  );
  const dialog = await screen.findByRole('dialog', { name: 'Export data' });
  return { user, view, dialog };
}

/** Opens the Exports page (all types the role includes). */
async function openPage(options: RenderAppOptions = {}) {
  const user = userEvent.setup();
  const view = renderApp('/admin/exports', options);
  await screen.findByRole('heading', { level: 1, name: 'Exports' });
  const start = await screen.findByRole('button', { name: 'Start export' });
  return { user, view, start };
}

describe('ExportDialog - what is offered', () => {
  it('offers an Admin the raw redirect-event type on the Exports page', async () => {
    await openPage();

    const kind = screen.getByLabelText('What to export');
    expect(
      within(kind)
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toEqual([
      'Analytics (aggregate counts)',
      'URL pairs',
      'Redirect events (raw, masked)',
    ]);
  });

  it('never shows a read-only user the raw redirect-event type', async () => {
    await openPage({ as: 'read-only' });

    const kind = screen.getByLabelText('What to export');
    expect(
      within(kind)
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toEqual(['Analytics (aggregate counts)', 'URL pairs']);
    expect(screen.queryByText(/Redirect events \(raw/)).not.toBeInTheDocument();
    // Nothing was asked of the export routes by showing the page.
    expect(
      mockBackend.requests.filter((entry) => entry.path.includes('/exports')),
    ).toEqual([]);
  });

  it('has no file-path field and no full-IP option', async () => {
    const { dialog } = await openDialog();

    expect(within(dialog).queryByLabelText(/path/i)).not.toBeInTheDocument();
    expect(within(dialog).queryByLabelText(/full ip/i)).not.toBeInTheDocument();
    expect(within(dialog).queryByRole('checkbox')).not.toBeInTheDocument();
    // The privacy notice sits next to the export control.
    expect(
      within(dialog).getByRole('complementary', { name: 'Privacy notice' }),
    ).toBeInTheDocument();
  });

  it('offers the formats of the chosen type only', async () => {
    const { user } = await openPage();

    const formats = () =>
      within(screen.getByLabelText('Format'))
        .getAllByRole('option')
        .map((option) => (option as HTMLOptionElement).value);
    expect(formats()).toEqual(['csv', 'json']);

    await user.selectOptions(
      screen.getByLabelText('What to export'),
      'url-pairs',
    );
    expect(formats()).toEqual(['csv', 'ndjson']);
    // A URL-pair export takes no link and no date range.
    expect(screen.queryByLabelText('Link (optional)')).not.toBeInTheDocument();
    expect(screen.getByTestId('export-scope')).toHaveTextContent(
      'Links: all active links',
    );
  });
});

describe('ExportDialog - starting and saving', () => {
  it('posts the range, polls the job and saves the inline result as a Blob', async () => {
    mockExports.configure({ readsBeforeDone: 2 });
    const before = Math.floor(Date.now() / 1000);
    const { user, dialog } = await openDialog();

    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));

    const status = await within(dialog).findByText(/Export finished: 2 rows/);
    expect(status).toHaveTextContent(/Saved as url-shortener-analytics-\d{8}-\d{6}Z\.csv\./);

    // One POST, with the CSRF token and exactly the declared members.
    expect(posts()).toHaveLength(1);
    expect(posts()[0]?.headers.get('X-CSRF-Token')).toBe(mockBackend.csrf);
    expect(posts()[0]?.headers.get('Content-Type')).toBe('application/json');
    const submission = mockExports.submissions[0];
    expect(submission?.status).toBe(202);
    const body = submission?.body as Record<string, unknown>;
    expect(Object.keys(body).sort()).toEqual(['bucket', 'format', 'from', 'to']);
    expect(body.format).toBe('csv');
    expect(body.bucket).toBe('hour');
    // The default range: the last 24 hours, ending when it was started.
    expect(body.to).toBeGreaterThanOrEqual(before);
    expect(Number(body.to) - Number(body.from)).toBe(86_400);

    // Polled until terminal: queued, running, succeeded.
    expect(statusReads()).toHaveLength(3);
    expect(statusReads().every((read) => !read.headers.has('X-CSRF-Token'))).toBe(
      true,
    );

    // The file: the data as it came, as CSV, under a name built here.
    const files = await downloads.files();
    expect(files).toHaveLength(1);
    expect(files[0]?.text).toBe(MOCK_EXPORT_DATA.analytics.csv?.data);
    expect(files[0]?.type).toBe('text/csv;charset=utf-8');
    expect(files[0]?.fileName).toMatch(
      /^url-shortener-analytics-\d{8}-\d{6}Z\.csv$/,
    );
    expect(files[0]?.url).toMatch(/^blob:/);
    // The temporary anchor is gone and the object URL is revoked.
    expect(document.querySelector('a[download]')).toBeNull();
    await waitFor(
      () => {
        expect(downloads.revoked()).toEqual([files[0]?.url]);
      },
      { timeout: OBJECT_URL_LIFETIME_MS + 4_000 },
    );
  });

  it('stops polling once the job has ended', async () => {
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export finished/);

    const reads = statusReads().length;
    await sleep(QUIET_MS);
    expect(statusReads()).toHaveLength(reads);
    expect(downloads.count()).toBe(1);
  });

  it('saves a JSON analytics export as application/json', async () => {
    const { user, dialog } = await openDialog();
    await user.selectOptions(within(dialog).getByLabelText('Format'), 'json');
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export finished: 1 row,/);

    const [file] = await downloads.files();
    expect(file?.type).toBe('application/json;charset=utf-8');
    expect(file?.fileName).toMatch(/\.json$/);
    expect(JSON.parse(file?.text ?? '')).toEqual([
      {
        bucket_start: 1796428800,
        redirects: 7,
        successful_redirects: 6,
        failed_redirects: 1,
        suspicious: 0,
      },
    ]);
  });

  it('exports URL pairs as NDJSON without a date range', async () => {
    const { user, start } = await openPage();
    await user.selectOptions(screen.getByLabelText('What to export'), 'url-pairs');
    await user.selectOptions(screen.getByLabelText('Format'), 'ndjson');
    await user.click(start);
    await screen.findByText(/Export finished: 1 row,/);

    expect(mockExports.submissions[0]?.body).toEqual({ format: 'ndjson' });
    const [file] = await downloads.files();
    expect(file?.type).toBe('application/x-ndjson;charset=utf-8');
    expect(file?.fileName).toMatch(/^url-shortener-url-pairs-.*\.ndjson$/);
    expect(file?.text).toBe(MOCK_EXPORT_DATA['url-pairs'].ndjson?.data);
  });

  it('exports raw redirect events of one link for an Admin', async () => {
    const { user, start } = await openPage();
    await user.selectOptions(
      screen.getByLabelText('What to export'),
      'redirect-events',
    );
    await user.type(screen.getByLabelText('Link (optional)'), 'promo-1');
    await user.click(start);
    await screen.findByText(/Export finished: 2 rows/);

    expect(posts('redirect-events')).toHaveLength(1);
    const body = mockExports.submissions[0]?.body as Record<string, unknown>;
    expect(Object.keys(body).sort()).toEqual(['format', 'from', 'slug', 'to']);
    expect(body.slug).toBe('promo-1');
    const [file] = await downloads.files();
    expect(file?.fileName).toMatch(/^url-shortener-redirect-events-.*\.csv$/);
    // The neutralised formula cell arrives byte for byte.
    expect(file?.text).toContain(`"'=HYPERLINK(""http://x"",""y"")"`);
  });

  it('refuses a malformed link before anything is sent', async () => {
    const { user, start } = await openPage();
    await user.type(screen.getByLabelText('Link (optional)'), '../x');
    await user.click(start);

    expect(await screen.findByText(/Not a short code/)).toBeInTheDocument();
    expect(posts()).toHaveLength(0);
  });

  it('never renders the exported data, whatever it holds', async () => {
    const hostile = 'full_url,slug\n<img src=x onerror=alert(1)>,<script>alert(2)</script>\n';
    mockExports.configure({ result: { rows: 1, data: hostile } });
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export finished: 1 row,/);

    expect(document.querySelector('img')).toBeNull();
    expect(document.querySelector('script')).toBeNull();
    expect(document.body.textContent).not.toContain('onerror');
    // It is in the file, untouched.
    expect((await downloads.files())[0]?.text).toBe(hostile);
  });

  it('saves the same file again on "Save again", without a new request', async () => {
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export finished/);
    const reads = statusReads().length;

    await user.click(within(dialog).getByRole('button', { name: 'Save again' }));

    const files = await downloads.files();
    expect(files).toHaveLength(2);
    expect(files[1]?.text).toBe(files[0]?.text);
    expect(files[1]?.fileName).toBe(files[0]?.fileName);
    expect(posts()).toHaveLength(1);
    expect(statusReads()).toHaveLength(reads);
  });
});

describe('ExportDialog - one export at a time', () => {
  it('starts one job for a double click', async () => {
    mockExports.configure({ readsBeforeDone: 1 });
    const { user, dialog } = await openDialog();
    const start = within(dialog).getByRole('button', { name: 'Start export' });

    await user.dblClick(start);
    await within(dialog).findByText(/Export finished/);

    expect(posts()).toHaveLength(1);
    expect(mockExports.jobIds).toEqual(['j-1']);
    expect(downloads.count()).toBe(1);
  });

  it('ignores the start button while a job is running', async () => {
    mockExports.configure({ readsBeforeDone: 50 });
    const { user, start } = await openPage();

    await user.click(start);
    await screen.findByText(/Export running|waiting in the queue/);
    expect(start).toHaveAttribute('aria-disabled', 'true');
    await user.click(start);
    await user.click(start);

    expect(posts()).toHaveLength(1);
    expect(mockExports.jobIds).toEqual(['j-1']);
  });

  it('shows the rows written so far while the job runs', async () => {
    mockExports.configure({ readsBeforeDone: 50 });
    const { user, start } = await openPage();
    await user.click(start);

    expect(
      await screen.findByText(/Export running: \d+ rows? so far…/, undefined, {
        timeout: 8_000,
      }),
    ).toBeInTheDocument();
  });
});

describe('ExportDialog - stop conditions', () => {
  it('stops polling when the dialog is closed', async () => {
    mockExports.configure({ readsBeforeDone: 50 });
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export running|waiting in the queue/);

    await user.click(within(dialog).getByRole('button', { name: 'Close' }));
    await waitFor(() => {
      expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    });
    const reads = statusReads().length;
    await sleep(QUIET_MS);

    expect(statusReads()).toHaveLength(reads);
    expect(downloads.count()).toBe(0);
    // Focus is back on the control that opened the dialog.
    expect(
      screen.getByRole('button', { name: 'Export analytics…' }),
    ).toHaveFocus();
  });

  it('stops polling and drops the export state on sign-out', async () => {
    mockExports.configure({ readsBeforeDone: 50 });
    const queryClient = createQueryClient();
    const { user, start } = await openPage({ queryClient });
    await user.click(start);
    await screen.findByText(/Export running|waiting in the queue/);

    await user.click(screen.getByRole('button', { name: 'Log out' }));
    await screen.findByRole('button', { name: 'Sign in' });
    const reads = statusReads().length;
    await sleep(QUIET_MS);

    expect(statusReads()).toHaveLength(reads);
    expect(
      queryClient
        .getQueryCache()
        .getAll()
        .filter((query) => query.queryKey[0] !== 'auth'),
    ).toEqual([]);
    expect(queryClient.getMutationCache().getAll()).toEqual([]);
    expect(downloads.count()).toBe(0);
  });

  it('stops polling and drops the export state on a 401', async () => {
    mockExports.configure({ readsBeforeDone: 50 });
    const queryClient = createQueryClient();
    const { user, start } = await openPage({ queryClient });
    await user.click(start);
    await screen.findByText(/Export running|waiting in the queue/);

    // The session ends on the server; the next status read is a 401.
    mockBackend.expireSession();
    await screen.findByRole('button', { name: 'Sign in' }, { timeout: 10_000 });
    const reads = statusReads().length;
    await sleep(QUIET_MS);

    expect(statusReads()).toHaveLength(reads);
    expect(
      queryClient
        .getQueryCache()
        .getAll()
        .filter((query) => query.queryKey[0] !== 'auth'),
    ).toEqual([]);
    expect(queryClient.getMutationCache().getAll()).toEqual([]);
    expect(downloads.count()).toBe(0);
  });

  it('keeps the finished file out of the cache once the page is left', async () => {
    const queryClient = createQueryClient();
    const { user, dialog } = await openDialog({ queryClient });
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export finished/);

    await user.click(within(dialog).getByRole('button', { name: 'Close' }));

    await waitFor(() => {
      expect(
        queryClient
          .getQueryCache()
          .getAll()
          .filter((query) => query.queryKey[0] === 'exports'),
      ).toEqual([]);
    });
  });
});

describe('ExportDialog - failures', () => {
  it('surfaces the over-cap error, offers to narrow, and saves nothing', async () => {
    mockExports.configure({ outcome: 'too_large', readsBeforeDone: 1 });
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));

    const alert = await within(dialog).findByRole('alert');
    expect(alert).toHaveTextContent('Export too large');
    expect(alert).toHaveTextContent('there is no partial file');
    expect(alert).toHaveTextContent(
      'Choose a shorter date range or a larger bucket, or one link.',
    );
    // The server's own words and code are quoted.
    expect(alert).toHaveTextContent('invalid_field');
    expect(alert).toHaveTextContent('result too large; narrow the range/filter');
    // No file, no "Save again", and no further polling.
    expect(downloads.count()).toBe(0);
    expect(
      within(dialog).queryByRole('button', { name: 'Save again' }),
    ).not.toBeInTheDocument();
    const reads = statusReads().length;
    await sleep(QUIET_MS);
    expect(statusReads()).toHaveLength(reads);
    // The export can be started again once it was narrowed.
    expect(
      within(dialog).getByRole('button', { name: 'Export again' }),
    ).not.toHaveAttribute('aria-disabled', 'true');
  });

  it('tells a raw-event exporter to pick one link when over the cap', async () => {
    mockExports.configure({ outcome: 'too_large' });
    const { user, start } = await openPage();
    await user.selectOptions(
      screen.getByLabelText('What to export'),
      'redirect-events',
    );
    await user.click(start);

    expect(await screen.findByRole('alert')).toHaveTextContent(
      'Choose a shorter date range, or export one link.',
    );
    expect(downloads.count()).toBe(0);
  });

  it('explains a failed and a cancelled job without offering a file', async () => {
    mockExports.configure({ outcome: 'failed' });
    const { user, start } = await openPage();
    await user.click(start);
    expect(await screen.findByRole('alert')).toHaveTextContent(
      /Export failed.*Nothing was saved/,
    );

    mockExports.configure({ outcome: 'cancelled' });
    await user.click(screen.getByRole('button', { name: 'Export again' }));
    await waitFor(() => {
      expect(screen.getByRole('alert')).toHaveTextContent('Export cancelled');
    });
    expect(downloads.count()).toBe(0);
  });

  it('explains a full job queue and retries on request', async () => {
    mockExports.setBusy(1);
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));

    const alert = await within(dialog).findByRole('alert');
    expect(alert).toHaveTextContent('Starting the export failed: Server busy');
    expect(alert).toHaveTextContent('Too many exports are waiting');
    expect(alert).toHaveTextContent('busy');
    expect(statusReads()).toHaveLength(0);

    await user.click(within(alert).getByRole('button', { name: 'Try again' }));
    await within(dialog).findByText(/Export finished/);
    expect(posts()).toHaveLength(2);
    expect(downloads.count()).toBe(1);
  });

  it('explains a spent mutation budget with the time to wait', async () => {
    mockBackend.rateLimitMutations(1);
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));

    const alert = await within(dialog).findByRole('alert');
    expect(alert).toHaveTextContent('Too many requests');
    expect(alert).toHaveTextContent(
      `Try again in ${String(MOCK_MUTATION_RETRY_AFTER_SECONDS)} s.`,
    );
    expect(mockExports.jobIds).toEqual([]);
  });

  it('explains a refusal for the role', async () => {
    server.use(
      http.post(apiPath('/exports/analytics'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json(
          {
            error: {
              code: 'not_authorized',
              message: 'permission denied',
              request_id: 'req_denied',
            },
          },
          { status: 403 },
        );
      }),
    );
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));

    const alert = await within(dialog).findByRole('alert');
    expect(alert).toHaveTextContent('Not allowed');
    expect(alert).toHaveTextContent('Your role does not permit this export');
    expect(alert).toHaveTextContent('req_denied');
    expect(within(alert).queryByRole('button')).not.toBeInTheDocument();
  });

  it('explains an unreachable server', async () => {
    server.use(
      http.post(apiPath('/exports/analytics'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.error();
      }),
    );
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));

    const alert = await within(dialog).findByRole('alert');
    expect(alert).toHaveTextContent('Server unreachable');
    expect(within(alert).getByRole('button', { name: 'Try again' })).toBeEnabled();
  });

  it('says so when the job is gone after a server restart', async () => {
    mockExports.configure({ readsBeforeDone: 50 });
    const { user, start } = await openPage();
    await user.click(start);
    await screen.findByText(/Export running|waiting in the queue/);

    mockExports.restart();

    const alert = await screen.findByRole('alert', undefined, { timeout: 10_000 });
    expect(alert).toHaveTextContent('Export no longer available');
    expect(alert).toHaveTextContent('lost when the server restarts');
    expect(alert).toHaveTextContent('256 most recent jobs');
    // Nothing is polled any more, and a new export can be started.
    const reads = statusReads().length;
    await sleep(QUIET_MS);
    expect(statusReads()).toHaveLength(reads);
    expect(start).not.toHaveAttribute('aria-disabled', 'true');
    expect(downloads.count()).toBe(0);
  });

  it('stops on a rate-limited status read and checks again on request', async () => {
    mockExports.configure({ readsBeforeDone: 1 });
    const { user, start } = await openPage();
    mockBackend.rateLimitReads(0);
    await user.click(start);
    await screen.findByText(/waiting in the queue/);
    mockBackend.rateLimitReads(1);

    const alert = await screen.findByRole('alert', undefined, { timeout: 10_000 });
    expect(alert).toHaveTextContent('Too many requests');
    const reads = statusReads().length;
    await sleep(QUIET_MS);
    expect(statusReads()).toHaveLength(reads);

    await user.click(within(alert).getByRole('button', { name: 'Check again' }));
    await screen.findByText(/Export finished/);
    expect(downloads.count()).toBe(1);
    expect(posts()).toHaveLength(1);
  });

  it('refuses a "succeeded" record without its data', async () => {
    server.use(
      http.get(apiPath('/exports/:id'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          id: 'j-1',
          command: 'export.analytics',
          state: 'succeeded',
          progress: { done: 1, total: 1 },
          result: { rows: 1 },
          created_at: '2026-12-05T18:00:12Z',
        });
      }),
    );
    const { user, dialog } = await openDialog();
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));

    const alert = await within(dialog).findByRole('alert');
    expect(alert).toHaveTextContent('Unexpected response');
    expect(downloads.count()).toBe(0);
  });
});
