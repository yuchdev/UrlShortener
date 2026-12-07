import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it } from 'vitest';

import { createQueryClient } from '../app/providers';
import { DEFAULT_DEBOUNCE_MS } from '../components/ui/DebouncedInput';
import type { AuditLogEntry } from '../model/auditLog';
import { hasHiddenCharacters } from '../model/displayText';
import { FAKE_TIME_TEST_TIMEOUT_MS, installFakeTime } from '../test/fakeTime';
import {
  AUDIT_DECLARED_PARAMS,
  DEFAULT_AUDIT_COUNT,
  makeAuditEntry,
  mockAuditLog,
} from '../test/msw/auditLog';
import { apiPath } from '../test/msw/handlers';
import {
  MOCK_RETRY_AFTER_SECONDS,
  mockBackend,
  READ_ONLY_IDENTITY,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp, type RenderAppOptions } from '../test/renderApp';

const API = '/admin/api/v1';
const AUDIT = `${API}/audit-log`;

const COLUMNS = [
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
] as const;

type Column = (typeof COLUMNS)[number];

async function openPage(
  path = '/admin/audit-log',
  options: RenderAppOptions = {},
) {
  const view = renderApp(path, options);
  await screen.findByRole('table', { name: 'Audit log' });
  return view;
}

function requests() {
  return mockBackend.requestsTo('GET', AUDIT);
}

/** The query parameters of one audit request, as an object. */
function paramsOf(index: number): Record<string, string> {
  const path = requests().at(index)?.path;
  if (path === undefined) {
    throw new Error('no such audit request');
  }
  return Object.fromEntries(new URL(path, 'http://console.test').searchParams);
}

function bodyRows(): HTMLElement[] {
  const table = screen.getByRole('table', { name: 'Audit log' });
  return within(table).getAllByRole('row').slice(1);
}

function cell(row: HTMLElement, column: Column): HTMLElement {
  const found = within(row).getAllByRole('cell')[COLUMNS.indexOf(column)];
  if (found === undefined) {
    throw new Error(`no ${column} cell`);
  }
  return found;
}

function column(name: Column): (string | null)[] {
  return bodyRows().map((row) => cell(row, name).textContent);
}

/** The audit filter bar (the table's column menu repeats some labels). */
function filterBar() {
  return within(screen.getByRole('search', { name: 'Audit log filters' }));
}

function navLabels(): (string | null)[] {
  const nav = screen.getByRole('navigation', { name: 'Main navigation' });
  return within(nav)
    .getAllByRole('link')
    .map((link) => link.textContent);
}

describe('Audit log: list', () => {
  it('requests exactly the declared parameters and shows the columns', async () => {
    await openPage();

    expect(requests()).toHaveLength(1);
    const sent = paramsOf(0);
    expect(Object.keys(sent).sort()).toEqual(['from', 'page', 'page_size', 'to']);
    for (const name of Object.keys(sent)) {
      expect(AUDIT_DECLARED_PARAMS).toContain(name);
    }
    expect(sent.page).toBe('1');
    expect(sent.page_size).toBe('50');
    // The default global range: the last 24 hours, in epoch seconds.
    expect(sent.from).toMatch(/^\d{9,10}$/);
    expect(Number(sent.to) - Number(sent.from)).toBe(86_400);

    const table = screen.getByRole('table', { name: 'Audit log' });
    const headers = within(table).getAllByRole('columnheader');
    expect(headers.map((header) => header.textContent)).toEqual([...COLUMNS]);
    // Fixed order: no header sorts.
    for (const header of headers) {
      expect(header).not.toHaveAttribute('aria-sort');
      expect(within(header).queryByRole('button')).not.toBeInTheDocument();
    }
    expect(
      screen.getByText(`Showing 1–50 of ${String(DEFAULT_AUDIT_COUNT)}`),
    ).toBeInTheDocument();
  });

  it('shows the rows in the server order, newest first', async () => {
    mockAuditLog.seed([
      makeAuditEntry(30, { action: 'oldest' }),
      makeAuditEntry(10, { action: 'newest' }),
      makeAuditEntry(20, { action: 'middle' }),
    ]);
    await openPage();
    expect(column('Action')).toEqual(['newest', 'middle', 'oldest']);
  });

  it('pages on the server', async () => {
    await openPage();
    await userEvent.click(screen.getByRole('button', { name: 'Next' }));

    expect(
      await screen.findByText(`Showing 51–60 of ${String(DEFAULT_AUDIT_COUNT)}`),
    ).toBeInTheDocument();
    expect(paramsOf(-1)).toMatchObject({ page: '2', page_size: '50' });
    expect(Object.keys(paramsOf(-1)).sort()).toEqual([
      'from',
      'page',
      'page_size',
      'to',
    ]);
    expect(bodyRows()).toHaveLength(10);
  });

  it('never sends a sort, a bucket or a timezone, whatever the URL says', async () => {
    await openPage(
      '/admin/audit-log?sort_by=occurred_at&sort_direction=asc&bucket=day&tz=utc' +
        '&range=7d&q=free&status=all&source_ip_hash=ab12&page_size=25',
    );
    const sent = paramsOf(0);
    expect(Object.keys(sent).sort()).toEqual(['from', 'page', 'page_size', 'to']);
    expect(sent.page_size).toBe('25');
    // The global range still applies: seven days.
    expect(Number(sent.to) - Number(sent.from)).toBe(7 * 86_400);
  });

  it('follows the global time range', async () => {
    await openPage();
    await userEvent.selectOptions(
      within(screen.getByRole('form', { name: 'Date range' })).getByLabelText(
        'Range',
      ),
      '30d',
    );
    await waitFor(() => {
      expect(requests()).toHaveLength(2);
    });
    const sent = paramsOf(-1);
    expect(Number(sent.to) - Number(sent.from)).toBe(30 * 86_400);
    expect(Object.keys(sent).sort()).toEqual(['from', 'page', 'page_size', 'to']);
  });

  it('says so when nothing was recorded', async () => {
    mockAuditLog.seed([]);
    renderApp('/admin/audit-log');
    expect(await screen.findByText('No audit entries')).toBeInTheDocument();
  });
});

describe('Audit log: filters', () => {
  it('sends every filter of the URL under its declared name', async () => {
    mockAuditLog.seed([
      makeAuditEntry(1, {
        console_user: 'mallory',
        action: 'login.failure',
        result: 'failure',
        target_type: 'session',
        target_id: 'abc-1',
        source_present: true,
      }),
      makeAuditEntry(2),
    ]);
    await openPage(
      '/admin/audit-log?user=mallory&action=login.failure&result=failure' +
        '&target_type=session&target_id=abc-1',
    );

    const sent = paramsOf(0);
    expect(sent).toMatchObject({
      user: 'mallory',
      action: 'login.failure',
      result: 'failure',
      target_type: 'session',
      target_id: 'abc-1',
      page: '1',
      page_size: '50',
    });
    expect(Object.keys(sent).sort()).toEqual([...AUDIT_DECLARED_PARAMS].sort());
    expect(column('Console User')).toEqual(['malloryUnverified name']);

    // The controls show what is applied.
    const bar = filterBar();
    expect(bar.getByLabelText('Console user')).toHaveValue('mallory');
    expect(bar.getByLabelText('Action')).toHaveValue('login.failure');
    expect(bar.getByLabelText('Result')).toHaveValue('failure');
    expect(bar.getByLabelText('Target type')).toHaveValue('session');
    expect(bar.getByLabelText('Target ID')).toHaveValue('abc-1');
  });

  it('drops a malformed filter from the URL instead of sending it', async () => {
    await openPage(
      `/admin/audit-log?user=${encodeURIComponent('a\u0007b')}` +
        `&action=${'x'.repeat(129)}&result=ok`,
    );
    const sent = paramsOf(0);
    expect(sent.user).toBeUndefined();
    expect(sent.action).toBeUndefined();
    expect(sent.result).toBe('ok');
  });

  it('applies a typed filter after the debounce, into the URL, on page 1', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const { router } = await openPage('/admin/audit-log?page=2');
    expect(paramsOf(-1).page).toBe('2');
    const before = requests().length;

    const { user, advance, until } = installFakeTime();
    const field = filterBar().getByLabelText('Action');
    await user.type(field, ' login.success ');
    await advance(DEFAULT_DEBOUNCE_MS - 1);
    expect(requests()).toHaveLength(before);
    expect(router.history.location.search).toBe('?page=2');

    await advance(1);
    await until(() => {
      expect(requests()).toHaveLength(before + 1);
    });
    // Trimmed, exact, and back on the first page.
    expect(router.history.location.search).toBe('?action=login.success');
    const sent = paramsOf(-1);
    expect(sent.action).toBe('login.success');
    expect(sent.page).toBe('1');
    expect(Object.keys(sent).sort()).toEqual([
      'action',
      'from',
      'page',
      'page_size',
      'to',
    ]);
    await until(() => {
      expect(new Set(column('Action'))).toEqual(new Set(['login.success']));
    });
  });

  it('keeps refused text in the field without applying it', async () => {
    await openPage('/admin/audit-log?user=alice');
    const before = requests().length;

    const { user, advance } = installFakeTime();
    const field = filterBar().getByLabelText('Console user');
    await user.clear(field);
    // 65 two-byte characters: 130 bytes.
    await user.paste('é'.repeat(65));
    await advance(10 * DEFAULT_DEBOUNCE_MS);

    expect(field).toHaveAttribute('aria-invalid', 'true');
    expect(field).toHaveAccessibleDescription(
      'Too long: 130 bytes, the limit is 128.',
    );
    expect(requests()).toHaveLength(before);
    expect(paramsOf(-1).user).toBe('alice');
  });

  it('clears all filters at once', async () => {
    const { router } = await openPage(
      '/admin/audit-log?user=alice&result=ok&page_size=25',
    );
    await userEvent.click(
      screen.getByRole('button', { name: 'Clear all filters' }),
    );
    await waitFor(() => {
      expect(router.history.location.search).toBe('?page_size=25');
    });
    await waitFor(() => {
      expect(paramsOf(-1).user).toBeUndefined();
    });
    expect(paramsOf(-1).result).toBeUndefined();
    expect(
      screen.queryByRole('button', { name: 'Clear all filters' }),
    ).not.toBeInTheDocument();
  });

  it('words the empty state for a filtered list', async () => {
    renderApp('/admin/audit-log?user=nobody-here');
    expect(
      await screen.findByText('No matching audit entries'),
    ).toBeInTheDocument();
  });
});

describe('Audit log: rendering', () => {
  it('lists field NAMES as text and never a value', async () => {
    mockAuditLog.seed([
      makeAuditEntry(1, {
        action: 'user.create',
        fields: ['password', 'role'],
      }),
      makeAuditEntry(2, { action: 'logout', fields: [] }),
    ]);
    await openPage();

    const [created, logout] = bodyRows();
    if (created === undefined || logout === undefined) {
      throw new Error('expected two rows');
    }
    const names = within(cell(created, 'Fields')).getByRole('list', {
      name: 'Field names',
    });
    expect(
      within(names)
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual(['password', 'role']);
    // An empty list is an em-dash, not an empty cell.
    expect(cell(logout, 'Fields')).toHaveTextContent('—');
    expect(within(cell(logout, 'Fields')).queryByRole('list')).toBeNull();
  });

  it('renders hostile strings literally, with hidden characters made visible', async () => {
    const markup = '<img src=x onerror="alert(1)">';
    mockAuditLog.seed([
      makeAuditEntry(1, {
        console_user: markup,
        action: 'login.failure',
        result: 'failure',
        target_id: undefined,
        fields: [],
      }),
      makeAuditEntry(2, {
        // A right-to-left override that would display "…exe.png".
        console_user: 'admin‮gnp.exe',
        action: 'user.\u0007create<script>alert(2)</script>',
        target_id: 'id​-zero-width',
        target_type: '<b>bold</b>',
        result: 'ok\u0000',
        transport: '<i>admin</i>',
        request_id: 'req⁦_1',
        fields: ['<svg onload=alert(3)>', 'na‮me'],
      }),
    ]);
    await openPage();
    const [first, second] = bodyRows();
    if (first === undefined || second === undefined) {
      throw new Error('expected two rows');
    }

    expect(within(cell(first, 'Console User')).getByText(markup)).toBeInTheDocument();
    expect(within(cell(second, 'Console User')).getByText('admin<U+202E>gnp.exe')).toBeInTheDocument();
    expect(cell(second, 'Action')).toHaveTextContent(
      'user.<U+0007>create<script>alert(2)</script>',
    );
    expect(cell(second, 'Target ID')).toHaveTextContent('id<U+200B>-zero-width');
    expect(cell(second, 'Target Type')).toHaveTextContent('<b>bold</b>');
    expect(cell(second, 'Result')).toHaveTextContent('ok<U+0000>');
    expect(cell(second, 'Transport')).toHaveTextContent('<i>admin</i>');
    expect(cell(second, 'Request ID')).toHaveTextContent('req<U+2066>_1');
    expect(
      within(cell(second, 'Fields'))
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual(['<svg onload=alert(3)>', 'na<U+202E>me']);

    // Nothing was parsed as markup, anywhere in the table.
    const table = screen.getByRole('table', { name: 'Audit log' });
    expect(table.querySelector('img, script, svg, b, i, iframe')).toBeNull();
    expect(table.querySelector('[onerror], [onload]')).toBeNull();
    // No raw control or bidi character reaches the document, tooltips
    // included.
    expect(hasHiddenCharacters(table.outerHTML)).toBe(false);
  });

  it('marks rows from an unauthenticated source', async () => {
    mockAuditLog.seed([
      makeAuditEntry(1, {
        console_user: 'root',
        action: 'login.failure',
        result: 'failure',
        target_id: undefined,
        fields: [],
        source_present: true,
      }),
      makeAuditEntry(2, {
        action: 'login.success',
        result: 'success',
        target_id: undefined,
        fields: [],
        source_present: true,
      }),
      makeAuditEntry(3),
    ]);
    await openPage();
    const [failed, succeeded, command] = bodyRows();
    if (
      failed === undefined ||
      succeeded === undefined ||
      command === undefined
    ) {
      throw new Error('expected three rows');
    }

    const mark = within(cell(failed, 'Console User')).getByText(
      'Unverified name',
    );
    expect(mark.closest('[title]')).toHaveAttribute(
      'title',
      expect.stringMatching(/unauthenticated caller/),
    );
    expect(
      within(cell(succeeded, 'Console User')).queryByText('Unverified name'),
    ).not.toBeInTheDocument();
    expect(
      within(cell(command, 'Console User')).queryByText('Unverified name'),
    ).not.toBeInTheDocument();
  });

  it('shows the source as presence only: there is no hash column', async () => {
    mockAuditLog.seed([
      makeAuditEntry(1, { source_present: true, request_id: 'req_net_1' }),
      makeAuditEntry(2, { source_present: false }),
    ]);
    await openPage();
    const [network, local] = bodyRows();
    if (network === undefined || local === undefined) {
      throw new Error('expected two rows');
    }

    expect(cell(network, 'Source')).toHaveTextContent('Network peer recorded');
    expect(cell(local, 'Source')).toHaveTextContent('—');
    expect(cell(local, 'Source')).toHaveTextContent('No network peer recorded');

    const headers = screen
      .getAllByRole('columnheader')
      .map((header) => (header.textContent ?? '').toLowerCase());
    expect(headers.some((text) => /hash|\bip\b/.test(text))).toBe(false);
    // Nor is one offered as a filter or asked of the server.
    expect(filterBar().queryByLabelText(/source|hash|\bip\b/i)).toBeNull();
    expect(
      filterBar()
        .getAllByRole('textbox')
        .map((field) => field.getAttribute('aria-label') ?? field.id),
    ).toHaveLength(5);
    expect(requests()[0]?.path).not.toMatch(/source|hash/);
  });

  it('refuses a row that carries a source hash', async () => {
    const leaked = {
      ...makeAuditEntry(1),
      source_ip_hash: 'c0ffee00c0ffee00',
    } as AuditLogEntry;
    mockAuditLog.seed([leaked]);
    renderApp('/admin/audit-log');

    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(document.body.innerHTML).not.toContain('c0ffee00');
  });

  it('shows absent optional values as a dash, never as null', async () => {
    mockAuditLog.seed([
      {
        occurred_at: makeAuditEntry(1).occurred_at,
        console_user: 'alice',
        transport: 'admin',
        action: 'user.disable',
        result: 'ok',
        source_present: false,
      },
    ]);
    await openPage();
    const [row] = bodyRows();
    if (row === undefined) {
      throw new Error('expected a row');
    }
    for (const name of [
      'Target Type',
      'Target ID',
      'Fields',
      'Request ID',
    ] as const) {
      expect(cell(row, name)).toHaveTextContent('—');
    }
    expect(row.textContent).not.toMatch(/null|undefined/);
    expect(within(row).queryByRole('button')).not.toBeInTheDocument();
  });

  it('copies a request id exactly as sent', async () => {
    const raw = 'req⁦_copy_1';
    mockAuditLog.seed([makeAuditEntry(1, { request_id: raw })]);
    const user = userEvent.setup();
    await openPage();

    await user.click(
      screen.getByRole('button', { name: 'Copy request ID req<U+2066>_copy_1' }),
    );
    expect(await screen.findByText('Copied')).toBeInTheDocument();
    await expect(navigator.clipboard.readText()).resolves.toBe(raw);
  });
});

describe('Audit log: refresh', () => {
  it('changes only on "Refresh"', async () => {
    await openPage();
    mockAuditLog.append(
      makeAuditEntry(0, { action: 'user.enable', console_user: 'carol' }),
    );
    // No poll: still one request, still the earlier rows.
    expect(requests()).toHaveLength(1);
    expect(column('Action')).not.toContain('user.enable');

    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    await waitFor(() => {
      expect(column('Action')[0]).toBe('user.enable');
    });
    expect(requests()).toHaveLength(2);
    expect(await screen.findByText('Audit log refreshed.')).toHaveAttribute(
      'role',
      'status',
    );
  });

  it('keeps the rows and says when to retry after a 429 on refresh', async () => {
    await openPage();
    const shown = column('Target ID');
    mockBackend.rateLimitReads(1);
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));

    expect(
      await screen.findByText(
        `This session sent too many requests. Try again in ${String(MOCK_RETRY_AFTER_SECONDS)} s.`,
      ),
    ).toBeInTheDocument();
    expect(column('Target ID')).toEqual(shown);
    expect(
      await screen.findByText('Refreshing the audit log failed.'),
    ).toBeInTheDocument();
    // Not retried behind the operator's back.
    expect(requests()).toHaveLength(2);

    await userEvent.click(screen.getByRole('button', { name: 'Try again' }));
    await waitFor(() => {
      expect(requests()).toHaveLength(3);
    });
    await waitFor(() => {
      expect(screen.queryByText(/Try again in/)).not.toBeInTheDocument();
    });
  });

  it('keeps the earlier page, marked stale, when the next page is rate limited', async () => {
    await openPage();
    mockBackend.rateLimitReads(1);
    await userEvent.click(screen.getByRole('button', { name: 'Next' }));

    expect(await screen.findByText(/Try again in/)).toBeInTheDocument();
    expect(screen.getByRole('table', { name: 'Audit log' })).toHaveAttribute(
      'data-stale',
      'true',
    );
    expect(screen.getByText(/\(earlier results\)/)).toBeInTheDocument();
    expect(bodyRows()).toHaveLength(50);
  });
});

describe('Audit log: permissions', () => {
  it('a read-only user has no nav item and a deep link sends nothing', async () => {
    renderApp('/admin/audit-log?user=alice', { as: 'read-only' });

    const main = await screen.findByRole('main');
    expect(within(main).getByText('Not available')).toBeInTheDocument();
    expect(
      within(main).getByText('Your role does not include the audit log.'),
    ).toBeInTheDocument();
    expect(
      within(main).queryByRole('heading', { name: 'Audit Log' }),
    ).not.toBeInTheDocument();
    // As on the real listener, the role's `auth.me` has no audit hint.
    expect(READ_ONLY_IDENTITY.permissions).not.toContain('audit_log:read');
    expect(navLabels()).not.toContain('Audit Log');
    expect(navLabels()).not.toContain('Console Users');
    expect(requests()).toHaveLength(0);
  });

  it('an admin has the nav item and the page', async () => {
    await openPage();
    expect(navLabels()).toContain('Audit Log');
    expect(
      screen.getByRole('heading', { level: 1, name: 'Audit Log' }),
    ).toBeInTheDocument();
  });

  it('a 403 from the server is handled as read-only: purge, no page, no nav', async () => {
    const client = createQueryClient();
    await openPage('/admin/audit-log', { queryClient: client });
    // Demoted in another session.
    mockBackend.signIn({ ...READ_ONLY_IDENTITY, username: 'alice' });
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));

    expect(await screen.findByText('Not available')).toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Audit log' }),
    ).not.toBeInTheDocument();
    await waitFor(() => {
      expect(navLabels()).not.toContain('Audit Log');
    });
    // The purge is an effect of the page having unmounted: await it.
    await waitFor(() => {
      expect(
        client
          .getQueryCache()
          .getAll()
          .map((query) => query.queryKey[0]),
      ).toEqual(['auth']);
    });
    expect(requests()).toHaveLength(2);
  });

  it('shows "Not permitted" without looping when only this route refuses', async () => {
    server.use(
      http.get(apiPath('/audit-log'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json(
          { error: { code: 'not_authorized', message: 'permission denied' } },
          { status: 403 },
        );
      }),
    );
    renderApp('/admin/audit-log');

    expect(await screen.findByText('Not permitted')).toBeInTheDocument();
    expect(screen.getByRole('alert')).toHaveTextContent(
      /does not have admin access to the audit log/,
    );
    expect(requests()).toHaveLength(1);
  });

  it('a 401 routes to the login page', async () => {
    await openPage();
    mockBackend.expireSession();
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
  });
});

describe('Admin-only caches', () => {
  it('logout purges the console-user and the audit-log cache', async () => {
    const client = createQueryClient();
    const scopes = () =>
      client
        .getQueryCache()
        .getAll()
        .map((query) => query.queryKey[0]);

    renderApp('/admin/console-users', { queryClient: client });
    await screen.findByRole('table', { name: 'Console users' });
    await userEvent.click(screen.getByRole('link', { name: 'Audit Log' }));
    await screen.findByRole('table', { name: 'Audit log' });
    expect(scopes()).toEqual(
      expect.arrayContaining(['auth', 'consoleUsers', 'auditLog']),
    );

    await userEvent.click(screen.getByRole('button', { name: 'Log out' }));
    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    // The login page is on screen as soon as the session is gone; the
    // final purge follows the unmount of the page that was open. Await it.
    await waitFor(() => {
      expect(scopes()).toEqual(['auth']);
    });
    expect(client.getMutationCache().getAll()).toHaveLength(0);
  });

  it('a 401 purges both as well', async () => {
    const client = createQueryClient();
    renderApp('/admin/console-users', { queryClient: client });
    await screen.findByRole('table', { name: 'Console users' });
    await userEvent.click(screen.getByRole('link', { name: 'Audit Log' }));
    await screen.findByRole('table', { name: 'Audit log' });

    mockBackend.expireSession();
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    // The request that answers 401 purges the cache while the page is still
    // mounted, and that page may register its (empty) entry again before
    // the route guard replaces it. `AuthProvider` therefore purges once
    // more after the unmount - an effect, so the state is awaited.
    await waitFor(() =>
      expect(
        client
          .getQueryCache()
          .getAll()
          .map((query) => query.queryKey[0]),
      ).toEqual(['auth']),
    );
  });
});
