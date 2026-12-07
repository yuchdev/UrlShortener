import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import type { AppRouter } from '../app/router';
import { DEFAULT_DEBOUNCE_MS } from '../components/ui/DebouncedInput';
import { apiPath } from '../test/msw/handlers';
import { apiErrorResponse, mockBackend } from '../test/msw/mockBackend';
import { FAKE_TIME_TEST_TIMEOUT_MS, installFakeTime } from '../test/fakeTime';
import { server } from '../test/msw/server';
import {
  makeUrlPair,
  mockUrlPairs,
  urlPairsResponse,
} from '../test/msw/urlPairs';
import { renderApp } from '../test/renderApp';

const LIST = '/admin/api/v1/url-pairs';

// Whole-application tests over 50-row pages: generous under a loaded,
// parallel run (each takes about a second on its own).
vi.setConfig({ testTimeout: 20_000 });

/** Query strings of every list request so far, oldest first. */
function listRequests(): URLSearchParams[] {
  return mockBackend
    .requestsTo('GET', LIST)
    .map((entry) => new URLSearchParams(entry.path.split('?')[1] ?? ''));
}

function lastRequest(): Record<string, string> {
  const all = listRequests();
  return Object.fromEntries(all[all.length - 1] ?? new URLSearchParams());
}

function search(router: AppRouter): Record<string, string> {
  return Object.fromEntries(
    new URLSearchParams(router.history.location.search),
  );
}

async function findTable(): Promise<HTMLElement> {
  return screen.findByRole('table', { name: 'URL pairs' });
}

/**
 * Short codes of the rendered rows, in display order. Read straight from
 * the DOM: role queries over a 50-row table are too slow to poll.
 */
function slugs(): (string | null)[] {
  return Array.from(
    document.querySelectorAll('tbody tr > td:first-child'),
    (cell) => cell.textContent,
  );
}

/** Asserts that the table shows a settled page starting with `first`. */
function expectSettled(first: string): void {
  expect(slugs()[0]).toBe(first);
  expect(document.querySelector('table')).toHaveAttribute('aria-busy', 'false');
}

/** Resolves once the table shows a settled page starting with `first`. */
async function settled(first: string): Promise<void> {
  await waitFor(() => {
    expectSettled(first);
  });
}

describe('URL pairs: list', () => {
  it('requests the first page with the list defaults and renders it', async () => {
    const { router } = renderApp('/admin/url-pairs');
    expect(
      await screen.findByRole('heading', { level: 1, name: 'URL Pairs' }),
    ).toBeInTheDocument();
    // First load: a spinner, not an empty table.
    expect(screen.getByText('Loading URL pairs')).toBeInTheDocument();

    const table = await findTable();
    expect(lastRequest()).toEqual({
      page: '1',
      page_size: '50',
      sort_by: 'created_at',
      sort_direction: 'desc',
    });
    expect(router.history.location.search).toBe('');

    // 113 active links, newest first.
    expect(slugs()).toHaveLength(50);
    expect(slugs()[0]).toBe('link-113');
    expect(screen.getByText('Showing 1–50 of 113')).toBeInTheDocument();
    expect(
      within(table)
        .getAllByRole('columnheader')
        .map((header) => header.textContent),
    ).toEqual([
      'Short code↕',
      'Target URL',
      'Status',
      'Redirects',
      'Last redirect',
      'Created▼',
      'Updated↕',
      'Actions',
    ]);

    const row = screen.getAllByRole('row')[1] as HTMLElement;
    expect(within(row).getByText('https://example.com/landing/113')).toHaveAttribute(
      'title',
      'https://example.com/landing/113',
    );
    expect(within(row).getByText('active')).toBeInTheDocument();
    expect(within(row).getByText('1,130')).toBeInTheDocument();
    // The target is untrusted: shown as text, never as (or in) a link.
    expect(
      within(row).getByText('https://example.com/landing/113').closest('a'),
    ).toBeNull();
    for (const link of within(table).getAllByRole('link')) {
      expect(link.getAttribute('href')).not.toContain('example.com');
    }
  });

  it('formats timestamps in the display timezone and marks never-accessed links', async () => {
    renderApp('/admin/url-pairs?tz=utc&sort_by=slug&sort_direction=asc');
    await findTable();
    const row = screen.getAllByRole('row')[1] as HTMLElement;
    const times = row.querySelectorAll('time');
    // link-001: created 2026-01-01T01:00Z, accessed one minute later.
    expect(times[0]).toHaveAttribute('datetime', '2026-01-01T01:01:00Z');
    expect(times[1]).toHaveAttribute('datetime', '2026-01-01T01:00:00Z');
    expect(times[1]?.textContent).toMatch(/2026.*01:00.*UTC/);
    // link-003 was never accessed.
    const third = screen.getAllByRole('row')[3] as HTMLElement;
    expect(within(third).getByText('Never')).toBeInTheDocument();
  });

  it('renders server strings verbatim, as text', async () => {
    const hostile = '<script>alert(1)</script><b>x</b>';
    mockUrlPairs.seed([
      makeUrlPair(1, {
        url: `https://example.com/?q=${hostile}`,
        created_at: 'not-a-date',
      }),
    ]);
    const { container } = renderApp('/admin/url-pairs');
    const table = await findTable();
    expect(
      within(table).getByText(`https://example.com/?q=${hostile}`),
    ).toBeInTheDocument();
    expect(table.querySelector('script, b')).toBeNull();
    // An unparsable timestamp is shown as sent.
    expect(within(table).getByText('not-a-date')).toBeInTheDocument();
    expect(container.querySelector('[dangerouslysetinnerhtml]')).toBeNull();
  });

  it('shows the empty state for an empty list', async () => {
    mockUrlPairs.seed([]);
    renderApp('/admin/url-pairs');
    expect(await screen.findByText('No URL pairs yet')).toBeInTheDocument();
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(screen.getByText('No results')).toBeInTheDocument();
  });

  it('shows a filter-specific empty state', async () => {
    renderApp('/admin/url-pairs?q=no-such-link');
    expect(
      await screen.findByText('No matching URL pairs'),
    ).toBeInTheDocument();
  });
});

describe('URL pairs: sorting', () => {
  it('sorts server-side: URL, request and aria-sort follow the toggle', async () => {
    const user = userEvent.setup();
    const { router } = renderApp('/admin/url-pairs');
    await findTable();
    const header = screen.getByRole('columnheader', { name: /Short code/ });
    const created = screen.getByRole('columnheader', { name: /Created/ });
    expect(header).toHaveAttribute('aria-sort', 'none');
    expect(created).toHaveAttribute('aria-sort', 'descending');

    const button = within(header).getByRole('button', { name: 'Short code' });
    await user.click(button);
    await settled('link-113');
    expect(search(router)).toEqual({
      sort_by: 'slug',
      sort_direction: 'desc',
    });
    expect(lastRequest()).toMatchObject({
      sort_by: 'slug',
      sort_direction: 'desc',
      page: '1',
    });
    expect(header).toHaveAttribute('aria-sort', 'descending');
    expect(created).toHaveAttribute('aria-sort', 'none');

    await user.click(button);
    await settled('link-001');
    expect(search(router)).toEqual({ sort_by: 'slug', sort_direction: 'asc' });
    expect(lastRequest()).toMatchObject({
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    expect(header).toHaveAttribute('aria-sort', 'ascending');
    // The same button element survived both refetches, focus included.
    expect(button).toBeInTheDocument();
    expect(button).toHaveFocus();
  });

  it('sorts from the keyboard and returns to page 1', async () => {
    const user = userEvent.setup();
    const { router } = renderApp('/admin/url-pairs?page=2');
    await findTable();
    await settled('link-063');

    screen.getByRole('button', { name: 'Updated' }).focus();
    await user.keyboard('{Enter}');
    await waitFor(() => {
      expect(search(router)).toEqual({
        sort_by: 'updated_at',
        sort_direction: 'desc',
      });
    });
    // updated_at runs against creation in the fixtures.
    await settled('link-001');
    expect(lastRequest()).toMatchObject({ page: '1', sort_by: 'updated_at' });

    await user.keyboard(' ');
    await settled('link-113');
    expect(lastRequest()).toMatchObject({ sort_direction: 'asc' });
    expect(screen.getByRole('button', { name: 'Updated' })).toHaveFocus();
  });

  it('offers no sort control on columns outside the allowlist', async () => {
    renderApp('/admin/url-pairs');
    await findTable();
    for (const name of ['Target URL', 'Status', 'Redirects', 'Last redirect']) {
      const header = screen.getByRole('columnheader', { name });
      expect(header).not.toHaveAttribute('aria-sort');
      expect(within(header).queryByRole('button')).not.toBeInTheDocument();
    }
    expect(
      screen
        .getAllByRole('columnheader')
        .filter((header) => header.hasAttribute('aria-sort')),
    ).toHaveLength(3);
  });

  it('ignores a sort field from the URL that is not allowlisted', async () => {
    renderApp('/admin/url-pairs?sort_by=total_redirects&sort_direction=asc');
    await findTable();
    expect(lastRequest()).toMatchObject({
      sort_by: 'created_at',
      sort_direction: 'desc',
    });
  });
});

describe('URL pairs: pagination', () => {
  it('pages through the list, keeping the previous page while loading', async () => {
    const user = userEvent.setup();
    let release: () => void = () => undefined;
    const gate = new Promise<void>((resolve) => {
      release = resolve;
    });
    server.use(
      http.get(apiPath('/url-pairs'), async ({ request }) => {
        mockBackend.record(request);
        if (new URL(request.url).searchParams.get('page') === '2') {
          await gate;
        }
        return urlPairsResponse(request);
      }),
    );

    const { router } = renderApp('/admin/url-pairs');
    const table = await findTable();
    const nav = screen.getByRole('navigation', { name: 'URL pairs pagination' });
    const next = within(nav).getByRole('button', { name: 'Next' });
    expect(within(nav).getByRole('button', { name: 'First' })).toHaveAttribute(
      'aria-disabled',
      'true',
    );
    expect(within(nav).getByText('Page 1 of 3')).toBeInTheDocument();

    await user.click(next);
    await waitFor(() => {
      expect(table).toHaveAttribute('aria-busy', 'true');
    });
    // Background fetch: the old rows stay, no first-load spinner.
    expect(slugs()[0]).toBe('link-113');
    expect(screen.queryByText('Loading URL pairs')).not.toBeInTheDocument();
    expect(search(router)).toEqual({ page: '2' });

    release();
    await settled('link-063');
    expect(lastRequest()).toMatchObject({ page: '2', page_size: '50' });
    expect(screen.getByText('Showing 51–100 of 113')).toBeInTheDocument();
    expect(within(nav).getByText('Page 2 of 3')).toBeInTheDocument();
    // Same table element, and the control kept focus through the refetch.
    expect(screen.getByRole('table')).toBe(table);
    expect(next).toHaveFocus();

    await user.click(within(nav).getByRole('button', { name: 'Last' }));
    await settled('link-013');
    expect(screen.getByText('Showing 101–113 of 113')).toBeInTheDocument();
    expect(next).toHaveAttribute('aria-disabled', 'true');
    expect(within(nav).getByRole('button', { name: 'Last' })).toHaveFocus();

    await user.click(within(nav).getByRole('button', { name: 'First' }));
    await settled('link-113');
    expect(router.history.location.search).toBe('');
  });

  it('operates the pagination from the keyboard', async () => {
    const user = userEvent.setup();
    const { router } = renderApp('/admin/url-pairs');
    await findTable();
    screen.getByRole('button', { name: 'Next' }).focus();
    await user.keyboard('{Enter}');
    await settled('link-063');
    await user.keyboard(' ');
    await settled('link-013');
    expect(search(router)).toEqual({ page: '3' });
    // On the last page the focused control is inert, not gone.
    await user.keyboard('{Enter}');
    expect(search(router)).toEqual({ page: '3' });
    expect(screen.getByRole('button', { name: 'Next' })).toHaveFocus();
  });

  it('changes the page size and returns to page 1', async () => {
    const { router } = renderApp('/admin/url-pairs?page=3');
    await findTable();
    await settled('link-013');

    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'Rows per page' }),
      '25',
    );
    await waitFor(() => {
      expect(slugs()).toHaveLength(25);
    });
    expect(search(router)).toEqual({ page_size: '25' });
    expect(lastRequest()).toMatchObject({ page: '1', page_size: '25' });
    expect(screen.getByText('Showing 1–25 of 113')).toBeInTheDocument();
    expect(screen.getByText('Page 1 of 5')).toBeInTheDocument();
  });

  it('recovers from a page past the end without looping', async () => {
    const { router } = renderApp('/admin/url-pairs?page=99');
    await findTable();
    await settled('link-013');
    expect(search(router)).toEqual({ page: '3' });
    expect(screen.getByText('Showing 101–113 of 113')).toBeInTheDocument();
    // The repair replaced the bad entry instead of stacking a new one.
    expect(router.history.length).toBe(1);

    // Exactly one request for the bad page and one for the repaired one. A
    // repair that looped would have issued its extra requests before the
    // next deliberate one, so the full sequence up to that one is compared.
    await userEvent.click(screen.getByRole('button', { name: 'First' }));
    await settled('link-113');
    expect(listRequests().map((query) => query.get('page'))).toEqual([
      '99',
      '3',
      '1',
    ]);
  });

  it('recovers when a filter leaves the current page past the end', async () => {
    const { router } = renderApp('/admin/url-pairs?page=3&status=disabled');
    // 5 disabled links: page 3 does not exist, page 1 is the last.
    await findTable();
    await waitFor(() => {
      expect(slugs()).toHaveLength(5);
    });
    expect(search(router)).toEqual({ status: 'disabled' });
    expect(screen.getByText('Showing 1–5 of 5')).toBeInTheDocument();
  });
});

describe('URL pairs: filters', () => {
  it('debounces the search into a single request and resets the page', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const { router } = renderApp('/admin/url-pairs?page=2');
    await findTable();
    await settled('link-063');
    const before = listRequests().length;

    // From here on time only passes when the test says so.
    const { user, advance, until } = installFakeTime();
    const box = screen.getByRole('searchbox', { name: 'Search URL pairs' });
    await user.type(box, 'link-10');
    expect(box).toHaveValue('link-10');
    // Seven keys, no pause yet: nothing was applied or requested.
    expect(search(router)).toEqual({ page: '2' });

    await advance(DEFAULT_DEBOUNCE_MS - 1);
    expect(search(router)).toEqual({ page: '2' });
    expect(listRequests()).toHaveLength(before);

    await advance(1);
    await until(() => {
      expect(search(router)).toEqual({ q: 'link-10' });
      expectSettled('link-109');
    });
    // link-100 .. link-109.
    expect(slugs()).toHaveLength(10);

    // Long after the debounce window nothing else has been committed ...
    await advance(10 * DEFAULT_DEBOUNCE_MS);
    expect(search(router)).toEqual({ q: 'link-10' });
    // Typing rewrote the history entry instead of adding one per pause.
    expect(router.history.length).toBe(1);
    expect(box).toHaveFocus();

    // ... and nothing else was requested: up to and including the next
    // deliberate request, the search accounts for exactly one.
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Status' }),
      'disabled',
    );
    await until(() => {
      expect(lastRequest()).toMatchObject({ status: 'disabled' });
    });
    expect(
      listRequests()
        .slice(before)
        .map((query) => Object.fromEntries(query)),
    ).toEqual([
      expect.objectContaining({ q: 'link-10', page: '1' }),
      expect.objectContaining({ q: 'link-10', status: 'disabled' }),
    ]);
  });

  it('neither applies nor requests search text the model refuses', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const { router } = renderApp('/admin/url-pairs?q=link-10');
    await findTable();
    await settled('link-109');
    const before = listRequests().length;

    const { user, advance, until } = installFakeTime();
    const box = screen.getByRole('searchbox', { name: 'Search URL pairs' });
    expect(box).toHaveValue('link-10');
    await user.clear(box);
    // 70 two-byte characters: 140 bytes, over the server's 128-byte limit.
    const tooLong = 'é'.repeat(70);
    await user.paste(tooLong);
    await advance(10 * DEFAULT_DEBOUNCE_MS);

    // The text stays for correction; the applied search is untouched.
    expect(box).toHaveValue(tooLong);
    expect(box).toHaveFocus();
    expect(box).toHaveAttribute('aria-invalid', 'true');
    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent('Too long: 140 bytes, the limit is 128.');
    expect(box.getAttribute('aria-describedby')).toContain(alert.id);
    expect(search(router)).toEqual({ q: 'link-10' });
    expect(slugs()).toHaveLength(10);
    expect(
      screen.getByRole('button', { name: 'Remove filter Search: link-10' }),
    ).toBeInTheDocument();

    // Corrected: it is committed like any other edit.
    await user.clear(box);
    await user.paste('link-11');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    await advance(DEFAULT_DEBOUNCE_MS);
    await until(() => {
      expect(search(router)).toEqual({ q: 'link-11' });
      expectSettled('link-113');
    });
    // The only request since the page settled is the one for valid text.
    expect(
      listRequests()
        .slice(before)
        .map((query) => query.get('q')),
    ).toEqual(['link-11']);
  });

  it('filters by status and by tag, each change returning to page 1', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const user = userEvent.setup();
    const { router } = renderApp('/admin/url-pairs?page=2');
    await findTable();
    await settled('link-063');

    const status = screen.getByRole('combobox', { name: 'Status' });
    expect(status).toHaveValue('');
    await user.selectOptions(status, 'disabled');
    await settled('link-118');
    expect(search(router)).toEqual({ status: 'disabled' });
    expect(lastRequest()).toMatchObject({ status: 'disabled', page: '1' });
    expect(slugs()).toHaveLength(5);

    // The tag filter is debounced: from here on time passes only when the
    // test says so, so no pause can open between two keys.
    const fake = installFakeTime();
    await fake.user.type(screen.getByRole('textbox', { name: 'Tag' }), ' even ');
    expect(search(router)).toEqual({ status: 'disabled' });
    await fake.advance(DEFAULT_DEBOUNCE_MS);
    await fake.until(() => {
      expect(search(router)).toEqual({ status: 'disabled', tag: 'even' });
    });
    await fake.until(() => {
      expect(slugs()).toEqual(['link-118', 'link-116', 'link-114']);
    });
    // The value was trimmed before it reached the request.
    expect(lastRequest()).toMatchObject({ status: 'disabled', tag: 'even' });

    const chips = screen.getByRole('list', { name: 'Active filters' });
    expect(
      within(chips)
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual(['Status: Disabled×', 'Tag: even×']);

    await fake.user.click(
      screen.getByRole('button', { name: 'Remove filter Status: Disabled' }),
    );
    await fake.until(() => {
      expect(search(router)).toEqual({ tag: 'even' });
    });
    expect(status).toHaveValue('');
    expect(screen.getByRole('search', { name: 'Filters' })).toHaveFocus();
  });

  it('drops a malformed filter value instead of sending it', async () => {
    const { router } = renderApp(
      `/admin/url-pairs?status=bogus&tag=${'x'.repeat(200)}&ip=203.0.113.9`,
    );
    await findTable();
    expect(lastRequest()).toEqual({
      page: '1',
      page_size: '50',
      sort_by: 'created_at',
      sort_direction: 'desc',
    });
    expect(screen.getByRole('combobox', { name: 'Status' })).toHaveValue('');
    expect(screen.getByRole('textbox', { name: 'Tag' })).toHaveValue('');
    expect(
      screen.queryByRole('list', { name: 'Active filters' }),
    ).not.toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/url-pairs');
  });

  it('clears every filter at once, keeping sort and page size', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => {
    const { router } = renderApp(
      '/admin/url-pairs?q=link-1&status=disabled&campaign=spring&page_size=25&sort_by=slug&sort_direction=asc',
    );
    // No disabled link belongs to that campaign: the view starts empty.
    expect(
      await screen.findByText('No matching URL pairs'),
    ).toBeInTheDocument();
    const searchBox = screen.getByRole('searchbox', {
      name: 'Search URL pairs',
    });
    expect(searchBox).toHaveValue('link-1');

    // Faked before the click, so any debounce it could start is observable.
    const { user, advance, until } = installFakeTime();
    await user.click(screen.getByRole('button', { name: 'Clear all filters' }));
    await until(() => {
      expectSettled('link-001');
    });
    expect(search(router)).toEqual({
      page_size: '25',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    expect(lastRequest()).toEqual({
      page: '1',
      page_size: '25',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    expect(searchBox).toHaveValue('');
    expect(screen.getByRole('combobox', { name: 'Status' })).toHaveValue('');
    expect(screen.getByRole('textbox', { name: 'Campaign' })).toHaveValue('');
    expect(
      screen.queryByRole('button', { name: 'Clear all filters' }),
    ).not.toBeInTheDocument();

    // The cleared search is not re-sent once its debounce has elapsed: the
    // URL stays clear, and the next deliberate request is the very next one.
    const count = listRequests().length;
    await advance(10 * DEFAULT_DEBOUNCE_MS);
    expect(search(router)).not.toHaveProperty('q');
    await user.click(screen.getByRole('button', { name: 'Next' }));
    await until(() => {
      expectSettled('link-026');
    });
    expect(
      listRequests()
        .slice(count)
        .map((query) => Object.fromEntries(query)),
    ).toEqual([
      { page: '2', page_size: '25', sort_by: 'slug', sort_direction: 'asc' },
    ]);
  });

  it('gives every filter control a visible label', async () => {
    renderApp('/admin/url-pairs');
    await findTable();
    const bar = screen.getByRole('search', { name: 'Filters' });
    for (const control of within(bar).getAllByRole('combobox')) {
      expect(control).toHaveAccessibleName();
    }
    expect(within(bar).getByText('Status').tagName).toBe('LABEL');
    expect(within(bar).getByText('Tag').tagName).toBe('LABEL');
    expect(within(bar).getByText('Campaign').tagName).toBe('LABEL');
    expect(screen.getByText('Search URL pairs').tagName).toBe('LABEL');
    expect(screen.getByText('Rows per page').tagName).toBe('LABEL');
    // No address-based or bot filters exist anywhere on the page.
    expect(screen.queryByLabelText(/\bIP\b/i)).not.toBeInTheDocument();
    expect(screen.queryByLabelText(/bot/i)).not.toBeInTheDocument();
  });
});

describe('URL pairs: URL round-trip', () => {
  it('restores the whole view from a shared link', async () => {
    renderApp(
      '/admin/url-pairs?q=landing&status=disabled&tag=even&page_size=25&sort_by=slug&sort_direction=asc&page=1',
    );
    await findTable();
    expect(lastRequest()).toEqual({
      q: 'landing',
      status: 'disabled',
      tag: 'even',
      page: '1',
      page_size: '25',
      sort_by: 'slug',
      sort_direction: 'asc',
    });
    expect(listRequests()).toHaveLength(1);
    expect(slugs()).toEqual(['link-114', 'link-116', 'link-118']);

    expect(
      screen.getByRole('searchbox', { name: 'Search URL pairs' }),
    ).toHaveValue('landing');
    expect(screen.getByRole('combobox', { name: 'Status' })).toHaveValue(
      'disabled',
    );
    expect(screen.getByRole('textbox', { name: 'Tag' })).toHaveValue('even');
    expect(screen.getByRole('combobox', { name: 'Rows per page' })).toHaveValue(
      '25',
    );
    expect(
      screen.getByRole('columnheader', { name: /Short code/ }),
    ).toHaveAttribute('aria-sort', 'ascending');
  });

  it('restores the page and undoes a step with Back', async () => {
    const user = userEvent.setup();
    const { router } = renderApp('/admin/url-pairs?page=2&page_size=25');
    await findTable();
    await settled('link-088');
    expect(screen.getByText('Page 2 of 5')).toBeInTheDocument();
    expect(screen.getByText('Showing 26–50 of 113')).toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: 'Next' }));
    await settled('link-063');
    router.history.back();
    await settled('link-088');
    expect(search(router)).toEqual({ page: '2', page_size: '25' });
  });
});

describe('URL pairs: errors', () => {
  it('shows the error with its request id and recovers on retry', async () => {
    const user = userEvent.setup();
    let failing = true;
    server.use(
      http.get(apiPath('/url-pairs'), ({ request }) => {
        mockBackend.record(request);
        return failing
          ? apiErrorResponse(429, 'rate_limited', 'too many requests')
          : urlPairsResponse(request);
      }),
    );

    renderApp('/admin/url-pairs');
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Too many requests');
    expect(alert).toHaveTextContent('Wait a moment, then try again.');
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(screen.queryByText('Loading URL pairs')).not.toBeInTheDocument();
    // The filters stay usable while the list is failing.
    expect(screen.getByRole('combobox', { name: 'Status' })).toBeEnabled();

    failing = false;
    await user.click(screen.getByRole('button', { name: 'Try again' }));
    await findTable();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(slugs()[0]).toBe('link-113');
  });

  it('shows a non-retryable error without a retry button', async () => {
    server.use(
      http.get(apiPath('/url-pairs'), ({ request }) => {
        mockBackend.record(request);
        return apiErrorResponse(400, 'invalid_request', 'invalid sort_by');
      }),
    );
    renderApp('/admin/url-pairs');
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Invalid request');
    expect(alert).toHaveTextContent('invalid sort_by');
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    expect(
      screen.queryByRole('button', { name: 'Try again' }),
    ).not.toBeInTheDocument();
    expect(listRequests()).toHaveLength(1);
  });

  it('reports a response that is not the list envelope', async () => {
    server.use(
      http.get(apiPath('/url-pairs'), ({ request }) => {
        mockBackend.record(request);
        // The command's own shape, without the transport mapping.
        return HttpResponse.json({ items: [], offset: 0, limit: 50, total: 0 });
      }),
    );
    renderApp('/admin/url-pairs');
    expect(await screen.findByRole('alert')).toHaveTextContent(
      'Unexpected response',
    );
  });
});

describe('URL pairs: rate limiting (429 rate_limited)', () => {
  it('reports a 429 on the first load without retrying, then loads on "Try again"', async () => {
    const user = userEvent.setup();
    mockBackend.rateLimitReads();
    renderApp('/admin/url-pairs');

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Too many requests');
    // The wait the server asked for (`Retry-After`), not a vague "moment".
    expect(alert).toHaveTextContent(/Try again in 42 s\./);
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(screen.queryByText('No URL pairs yet')).not.toBeInTheDocument();
    // The error is shown after exactly one request: no automatic retry.
    expect(listRequests()).toHaveLength(1);

    mockBackend.rateLimitReads(0);
    await user.click(screen.getByRole('button', { name: 'Try again' }));
    await settled('link-113');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(listRequests()).toHaveLength(2);
    expect(listRequests()[1]).toEqual(listRequests()[0]);
  });

  it('keeps the rows on screen when the next request is rate limited, then recovers on "Try again"', async () => {
    const user = userEvent.setup();
    const { router } = renderApp('/admin/url-pairs');
    const table = await findTable();
    await settled('link-113');
    const nav = screen.getByRole('navigation', { name: 'URL pairs pagination' });

    mockBackend.rateLimitReads();
    await user.click(within(nav).getByRole('button', { name: 'Next' }));
    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent('Too many requests');
    expect(alert).toHaveTextContent(/Request ID: req_test_\d+/);
    // The first page is still there (same element), marked as earlier data.
    expect(screen.getByRole('table', { name: 'URL pairs' })).toBe(table);
    expect(table).toHaveAttribute('data-stale', 'true');
    expect(slugs()).toHaveLength(50);
    expect(slugs()[0]).toBe('link-113');
    expect(
      screen.getByText('Showing 1–50 of 113 (earlier results)'),
    ).toBeInTheDocument();
    expect(search(router)).toEqual({ page: '2' });
    // One request for page 2, not retried.
    expect(listRequests()).toHaveLength(2);

    mockBackend.rateLimitReads(0);
    await user.click(screen.getByRole('button', { name: 'Try again' }));
    await settled('link-063');
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(table).not.toHaveAttribute('data-stale');
    expect(screen.getByText('Showing 51–100 of 113')).toBeInTheDocument();
    expect(listRequests()).toHaveLength(3);
    expect(lastRequest()).toMatchObject({ page: '2' });
  });
});

describe('URL pairs: roles', () => {
  function statusValues(): string[] {
    return within(screen.getByRole('combobox', { name: 'Status' }))
      .getAllByRole('option')
      .map((option) => (option as HTMLOptionElement).value);
  }

  it('lets a read-only user browse, without write-only options', async () => {
    renderApp('/admin/url-pairs', { as: 'read-only' });
    await findTable();
    expect(slugs()).toHaveLength(50);
    expect(screen.getByText('Showing 1–50 of 113')).toBeInTheDocument();
    // Listing all/deleted links needs the write permission.
    expect(statusValues()).toEqual(['', 'disabled', 'expired']);
    // Read-only controls are all there.
    expect(screen.getByRole('button', { name: 'Next' })).toBeInTheDocument();
    expect(
      screen.getAllByRole('button', { name: /^Copy short code / }),
    ).toHaveLength(50);
  });

  it('offers the write-only status values to an admin', async () => {
    const user = userEvent.setup();
    renderApp('/admin/url-pairs', { as: 'admin' });
    await findTable();
    expect(statusValues()).toEqual([
      '',
      'all',
      'disabled',
      'expired',
      'deleted',
    ]);

    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Status' }),
      'all',
    );
    await waitFor(() => {
      expect(screen.getByText('Showing 1–50 of 120')).toBeInTheDocument();
    });
    expect(lastRequest()).toMatchObject({ status: 'all' });
  });

  for (const status of ['deleted', 'all']) {
    it(`falls back to the default when a read-only user opens ?status=${status}`, async () => {
      const { router } = renderApp(
        `/admin/url-pairs?status=${status}&tag=odd&page_size=25`,
        { as: 'read-only' },
      );
      await findTable();
      // The default view (active links), not an error state ...
      expect(screen.queryByRole('alert')).not.toBeInTheDocument();
      expect(screen.getByRole('combobox', { name: 'Status' })).toHaveValue('');
      expect(statusValues()).toEqual(['', 'disabled', 'expired']);
      // ... and the refused value never reached the server: every list
      // request went out without `status`, the other URL state intact.
      const sent = listRequests();
      expect(sent.length).toBeGreaterThan(0);
      for (const params of sent) {
        expect(params.has('status')).toBe(false);
        expect(params.get('tag')).toBe('odd');
        expect(params.get('page_size')).toBe('25');
      }
      // The address no longer claims the view that is not shown.
      await waitFor(() => {
        const search = new URLSearchParams(router.history.location.search);
        expect(search.has('status')).toBe(false);
        expect(search.get('tag')).toBe('odd');
      });
    });
  }

  it('keeps ?status=deleted for an admin', async () => {
    renderApp('/admin/url-pairs?status=deleted', { as: 'admin' });
    await findTable();
    expect(lastRequest()).toMatchObject({ status: 'deleted' });
    expect(screen.getByRole('combobox', { name: 'Status' })).toHaveValue(
      'deleted',
    );
  });

  it('keeps a status a read-only user may request', async () => {
    const { router } = renderApp('/admin/url-pairs?status=disabled', {
      as: 'read-only',
    });
    await findTable();
    expect(lastRequest()).toMatchObject({ status: 'disabled' });
    expect(
      new URLSearchParams(router.history.location.search).get('status'),
    ).toBe('disabled');
  });
});

// The real route parses its query strictly: one undeclared or repeated
// parameter is `400 invalid_request` (the MSW mock does the same). These
// tests pin exactly what the page puts on the wire.
describe('URL pairs: wire parameters', () => {
  const LIST_DEFAULTS = {
    page: '1',
    page_size: '50',
    sort_by: 'created_at',
    sort_direction: 'desc',
  };

  it('sends only declared parameters, each once, with no filters set', async () => {
    renderApp('/admin/url-pairs');
    await findTable();
    const requests = listRequests();
    expect(requests).toHaveLength(1);
    expect([...(requests[0]?.keys() ?? [])].sort()).toEqual(
      Object.keys(LIST_DEFAULTS).sort(),
    );
    expect(lastRequest()).toEqual(LIST_DEFAULTS);
  });

  it.each([
    ['a non-default preset and UTC', 'range=30d&tz=utc'],
    [
      'a custom calendar range with a bucket',
      'range=custom&from=2026-11-01&to=2026-11-30&bucket=week&tz=utc',
    ],
  ])('never sends the global time range: %s', async (_name, range) => {
    renderApp(`/admin/url-pairs?${range}&q=landing&page_size=25`);
    await findTable();
    expect(lastRequest()).toEqual({
      ...LIST_DEFAULTS,
      page_size: '25',
      q: 'landing',
    });
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(screen.getByText('Showing 1–25 of 113')).toBeInTheDocument();
  });

  it('keeps the list request unchanged when the top bar selectors change', async () => {
    const user = userEvent.setup();
    const { router } = renderApp('/admin/url-pairs');
    await findTable();

    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Time range' }),
      '90d',
    );
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Timezone' }),
      'utc',
    );
    await waitFor(() => {
      expect(search(router)).toEqual({ range: '90d', tz: 'utc' });
    });
    await findTable();
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    // The range is not part of the list's query key: nothing was refetched.
    expect(listRequests().map((query) => Object.fromEntries(query))).toEqual([
      LIST_DEFAULTS,
    ]);
  });

  it('drops URL keys the list does not own instead of forwarding them', async () => {
    renderApp(
      '/admin/url-pairs?short_code=link-001&target_domain=example.com&evil=1&ev_page=2&page=1&page=2',
    );
    await findTable();
    expect(lastRequest()).toEqual(LIST_DEFAULTS);
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });

  it('falls back to the defaults for a hand-edited invalid URL', async () => {
    renderApp('/admin/url-pairs?page=0&sort_by=evil&page_size=abc');
    await findTable();
    expect(lastRequest()).toEqual(LIST_DEFAULTS);
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(screen.getByText('Showing 1–50 of 113')).toBeInTheDocument();
  });

  it('clamps a huge page to the offset cap, then recovers to the last page', async () => {
    const { router } = renderApp('/admin/url-pairs?page=99999999');
    await findTable();
    await settled('link-013');
    // 20001 is the last page the server accepts at 50 rows per page; the
    // unclamped value would have been refused with `invalid_request`.
    expect(listRequests().map((query) => query.get('page'))).toEqual([
      '20001',
      '3',
    ]);
    expect(search(router)).toEqual({ page: '3' });
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });

  it('does not send a search text the server would refuse for its byte length', async () => {
    renderApp(`/admin/url-pairs?q=${encodeURIComponent('é'.repeat(65))}`);
    await findTable();
    expect(lastRequest()).toEqual(LIST_DEFAULTS);
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });
});
