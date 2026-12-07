import { render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import { ApiError } from '../../api/apiClient';
import { installFakeTime } from '../../test/fakeTime';
import type {
  PageRequest,
  PageResponse,
  SortDirection,
} from '../../model/pagination';
import {
  PaginatedTable,
  type PaginatedTableProps,
  type TableColumn,
} from './PaginatedTable';

interface Row {
  id: string;
  name: string;
  note: string;
}

type Sort = 'name' | 'created_at';
const SORT_FIELDS: readonly Sort[] = ['name', 'created_at'];

const COLUMNS: readonly TableColumn<Row>[] = [
  { id: 'name', header: 'Name', hideable: false, cell: (row) => row.name },
  { id: 'note', header: 'Note', truncate: true, cell: (row) => row.note },
  { id: 'id', header: 'Identifier', cell: (row) => <code>{row.id}</code> },
  {
    id: 'extra',
    header: 'Extra',
    defaultHidden: true,
    cell: (row) => `extra-${row.id}`,
  },
];

// Deliberately not in any sorted order.
const ROWS: Row[] = [
  { id: 'r2', name: 'Bravo', note: 'second' },
  { id: 'r3', name: 'Charlie', note: 'third' },
  { id: 'r1', name: 'Alpha', note: 'first' },
];

function pageOf(
  items: Row[],
  total: number,
  page = 1,
  pageSize = 25,
): PageResponse<Row> {
  return { items, total, page, page_size: pageSize };
}

function makeControls(request: Partial<PageRequest<Sort>> = {}) {
  return {
    pageRequest: {
      page: 1,
      page_size: 25,
      sort_by: 'name' as Sort,
      sort_direction: 'asc' as SortDirection,
      ...request,
    },
    setPage: vi.fn<(page: number, options?: { replace?: boolean }) => void>(),
    setPageSize: vi.fn<(pageSize: number) => void>(),
    toggleSort: vi.fn<(sortBy: Sort) => void>(),
  };
}

function tableElement(
  overrides: Partial<PaginatedTableProps<Row, Sort>> = {},
) {
  return (
    <PaginatedTable<Row, Sort>
      label="Things"
      columns={COLUMNS}
      data={pageOf(ROWS, 3)}
      getRowId={(row) => row.id}
      pagination={makeControls()}
      sortFields={SORT_FIELDS}
      {...overrides}
    />
  );
}

function renderTable(overrides: Partial<PaginatedTableProps<Row, Sort>> = {}) {
  return render(tableElement(overrides));
}

function bodyRows(): HTMLElement[] {
  return screen.getAllByRole('row').slice(1);
}

describe('PaginatedTable: structure', () => {
  it('is a real, named table with column-scoped headers', () => {
    renderTable();
    const table = screen.getByRole('table', { name: 'Things' });
    expect(table.querySelector('caption')).toHaveTextContent('Things');
    const headers = within(table).getAllByRole('columnheader');
    expect(headers.map((header) => header.textContent)).toEqual([
      'Name▲',
      'Note',
      'Identifier',
    ]);
    for (const header of headers) {
      expect(header).toHaveAttribute('scope', 'col');
    }
  });

  it('renders the items exactly in the order the server sent them', () => {
    // sort_by=name asc is the request; the data is not in that order, and
    // the table must not "fix" it.
    renderTable();
    expect(
      bodyRows().map((row) => within(row).getAllByRole('cell')[0]?.textContent),
    ).toEqual(['Bravo', 'Charlie', 'Alpha']);
  });

  it('renders every item of the page (no client-side paging)', () => {
    const many = Array.from({ length: 60 }, (_, index) => ({
      id: `m${String(index)}`,
      name: `Name ${String(index)}`,
      note: '',
    }));
    renderTable({
      data: pageOf(many, 600, 1, 25),
      pagination: makeControls({ page_size: 25 }),
    });
    expect(bodyRows()).toHaveLength(60);
  });

  it('renders markup in server strings as text and truncates with a title', () => {
    const hostile = '<img src=x onerror="alert(1)">';
    const { container } = renderTable({
      data: pageOf([{ id: 'x', name: hostile, note: hostile }], 1),
    });
    expect(container.querySelector('img')).toBeNull();
    expect(screen.getAllByText(hostile)).toHaveLength(2);
    const note = screen.getAllByText(hostile)[1];
    expect(note).toHaveAttribute('title', hostile);
    expect(note).toHaveClass('truncate');
  });

  it('announces the visible range in a live region', () => {
    renderTable({
      data: pageOf(ROWS, 53, 3, 25),
      pagination: makeControls({ page: 3 }),
    });
    const status = screen.getByText('Showing 51–53 of 53');
    expect(status).toHaveAttribute('role', 'status');
    expect(status).toHaveAttribute('aria-live', 'polite');
  });
});

describe('PaginatedTable: states', () => {
  it('shows a spinner, and no table, while the first page loads', () => {
    renderTable({ data: undefined, isFetching: true });
    expect(screen.getByText('Loading Things')).toBeInTheDocument();
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(screen.queryByRole('navigation')).not.toBeInTheDocument();
  });

  it('keeps the previous rows, marked busy, during a background fetch', () => {
    renderTable({ isFetching: true });
    const table = screen.getByRole('table', { name: 'Things' });
    expect(table).toHaveAttribute('aria-busy', 'true');
    expect(bodyRows()).toHaveLength(3);
    expect(screen.getByText('Updating Things')).toBeInTheDocument();
    expect(screen.queryByText('Loading Things')).not.toBeInTheDocument();
  });

  it('is not busy once loaded', () => {
    renderTable();
    expect(screen.getByRole('table')).toHaveAttribute('aria-busy', 'false');
    expect(screen.queryByText('Updating Things')).not.toBeInTheDocument();
  });

  it('shows the empty state with page-specific copy', () => {
    renderTable({
      data: pageOf([], 0),
      emptyTitle: 'No things yet',
      emptyDescription: 'Create one first.',
    });
    expect(screen.getByText('No things yet')).toBeInTheDocument();
    expect(screen.getByText('Create one first.')).toBeInTheDocument();
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(screen.getByText('No results')).toHaveAttribute('role', 'status');
  });

  it('shows a retryable error with its request id and retries', async () => {
    const onRetry = vi.fn();
    renderTable({
      data: undefined,
      error: new ApiError(503, 'internal_error', 'boom', 'req_abc123'),
      onRetry,
    });
    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent('Something went wrong');
    expect(alert).toHaveTextContent('Request ID: req_abc123');
    // The raw server text of a 5xx is not shown.
    expect(alert).not.toHaveTextContent('boom');
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(screen.queryByText('Loading Things')).not.toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Try again' }));
    expect(onRetry).toHaveBeenCalledTimes(1);
  });

  it('offers no retry for an error that retrying cannot fix', () => {
    renderTable({
      data: undefined,
      error: new ApiError(400, 'invalid_request', 'invalid sort_by', 'req_9'),
      onRetry: vi.fn(),
    });
    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent('Invalid request');
    expect(alert).toHaveTextContent('invalid sort_by');
    expect(alert).toHaveTextContent('req_9');
    expect(
      screen.queryByRole('button', { name: 'Try again' }),
    ).not.toBeInTheDocument();
  });

  it('offers a way back to page 1 when a later page fails', async () => {
    const pagination = makeControls({ page: 4 });
    renderTable({
      data: undefined,
      error: new ApiError(400, 'invalid_request', 'invalid page'),
      pagination,
    });
    await userEvent.click(
      screen.getByRole('button', { name: 'Go to first page' }),
    );
    expect(pagination.setPage).toHaveBeenCalledWith(1);
  });
});

describe('PaginatedTable: rate limiting (429 rate_limited)', () => {
  const limited = () =>
    new ApiError(429, 'rate_limited', 'raw server text', 'req_limit_7');

  it('shows a clear error with the request id and a retry on the first load', async () => {
    const onRetry = vi.fn();
    renderTable({ data: undefined, error: limited(), onRetry });
    const alert = screen.getByRole('alert');
    expect(alert).toHaveTextContent('Too many requests');
    expect(alert).toHaveTextContent(/Wait a moment, then try again\./);
    expect(alert).toHaveTextContent('Request ID: req_limit_7');
    // The raw server text is not what the operator reads.
    expect(alert).not.toHaveTextContent('raw server text');
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(screen.queryByText('Loading Things')).not.toBeInTheDocument();
    expect(screen.queryByText('Nothing to show')).not.toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Try again' }));
    expect(onRetry).toHaveBeenCalledTimes(1);
  });

  it('keeps the rows under the error when a background refetch is rate limited', () => {
    // What React Query hands over after a failed refetch: data and error.
    renderTable({ error: limited(), onRetry: vi.fn() });
    expect(screen.getByRole('alert')).toHaveTextContent('Too many requests');
    expect(screen.getByRole('button', { name: 'Try again' })).toBeEnabled();
    const table = screen.getByRole('table', { name: 'Things' });
    expect(table).toHaveAttribute('aria-busy', 'false');
    expect(table).not.toHaveAttribute('data-stale');
    expect(bodyRows()).toHaveLength(3);
    expect(screen.getByText('Showing 1–3 of 3')).toBeInTheDocument();
    expect(screen.getByRole('navigation')).toBeInTheDocument();
  });

  it('keeps the rows already shown when the next page is rate limited, then shows the retried page', async () => {
    const onRetry = vi.fn();
    const view = renderTable({ data: pageOf(ROWS, 6, 1, 3), onRetry });
    const table = screen.getByRole('table', { name: 'Things' });

    // Page 2 was requested and refused: the query has no data of its own.
    const pagination = makeControls({ page: 2, page_size: 3 });
    view.rerender(
      tableElement({ data: undefined, error: limited(), onRetry, pagination }),
    );
    expect(screen.getByRole('alert')).toHaveTextContent('Too many requests');
    expect(screen.getByRole('alert')).toHaveTextContent('req_limit_7');
    expect(screen.getByRole('table', { name: 'Things' })).toBe(table);
    expect(table).toHaveAttribute('data-stale', 'true');
    expect(bodyRows().map((row) => within(row).getAllByRole('cell')[0]?.textContent)).toEqual(
      ['Bravo', 'Charlie', 'Alpha'],
    );
    expect(
      screen.getByText('Showing 1–3 of 6 (earlier results)'),
    ).toHaveAttribute('role', 'status');
    expect(screen.queryByText('Loading Things')).not.toBeInTheDocument();
    expect(screen.queryByText('Nothing to show')).not.toBeInTheDocument();
    // The pagination stays, so "Go to first page" is not needed.
    expect(screen.getByRole('navigation')).toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: 'Go to first page' }),
    ).not.toBeInTheDocument();
    // Kept rows are never mistaken for a page past the end.
    expect(pagination.setPage).not.toHaveBeenCalled();

    await userEvent.click(screen.getByRole('button', { name: 'Try again' }));
    expect(onRetry).toHaveBeenCalledTimes(1);

    // The retry is in flight, then succeeds with page 2.
    view.rerender(
      tableElement({
        data: undefined,
        error: limited(),
        isFetching: true,
        onRetry,
        pagination,
      }),
    );
    expect(table).toHaveAttribute('aria-busy', 'true');
    const second: Row[] = [{ id: 'r9', name: 'India', note: 'ninth' }];
    view.rerender(
      tableElement({ data: pageOf(second, 6, 2, 3), onRetry, pagination }),
    );
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
    expect(table).not.toHaveAttribute('data-stale');
    expect(table).toHaveAttribute('aria-busy', 'false');
    expect(bodyRows()).toHaveLength(1);
    expect(screen.getByText('Showing 4–4 of 6')).toBeInTheDocument();
  });

  it('keeps the rows for any failure a retry can fix (network, 5xx)', () => {
    const view = renderTable();
    for (const error of [
      new ApiError(0, 'network_error', 'x'),
      new ApiError(503, 'internal_error', 'x'),
    ]) {
      view.rerender(tableElement({ data: undefined, error }));
      expect(screen.getByRole('alert')).toBeInTheDocument();
      expect(screen.getByRole('table')).toHaveAttribute('data-stale', 'true');
      expect(bodyRows()).toHaveLength(3);
    }
  });

  it('does not keep rows for a failure a retry cannot fix', () => {
    const view = renderTable();
    view.rerender(
      tableElement({
        data: undefined,
        error: new ApiError(400, 'invalid_request', 'invalid sort_by'),
      }),
    );
    expect(screen.getByRole('alert')).toHaveTextContent('Invalid request');
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
  });
});

describe('PaginatedTable: sorting', () => {
  it('makes exactly the allowlisted columns sortable', () => {
    renderTable();
    const name = screen.getByRole('columnheader', { name: /Name/ });
    expect(name).toHaveAttribute('aria-sort', 'ascending');
    expect(within(name).getByRole('button', { name: 'Name' })).toBeVisible();

    for (const label of ['Note', 'Identifier']) {
      const header = screen.getByRole('columnheader', { name: label });
      expect(header).not.toHaveAttribute('aria-sort');
      expect(within(header).queryByRole('button')).not.toBeInTheDocument();
    }
  });

  it('reflects the requested sort in aria-sort', () => {
    const { rerender } = renderTable({
      pagination: makeControls({ sort_direction: 'desc' }),
    });
    const name = screen.getByRole('columnheader', { name: /Name/ });
    expect(name).toHaveAttribute('aria-sort', 'descending');

    rerender(
      tableElement({
        pagination: makeControls({
          sort_by: 'created_at',
          sort_direction: 'desc',
        }),
      }),
    );
    expect(name).toHaveAttribute('aria-sort', 'none');
  });

  it('requests a sort toggle by mouse and by keyboard', async () => {
    const user = userEvent.setup();
    const pagination = makeControls();
    renderTable({ pagination });
    const button = screen.getByRole('button', { name: 'Name' });

    await user.click(button);
    expect(pagination.toggleSort).toHaveBeenLastCalledWith('name');

    button.focus();
    await user.keyboard('{Enter}');
    await user.keyboard(' ');
    expect(pagination.toggleSort).toHaveBeenCalledTimes(3);
  });
});

describe('PaginatedTable: pagination', () => {
  it('labels the navigation and disables First/Previous on page 1', async () => {
    const pagination = makeControls();
    renderTable({ data: pageOf(ROWS, 60), pagination });
    const nav = screen.getByRole('navigation', { name: 'Things pagination' });
    expect(within(nav).getByText('Page 1 of 3')).toBeInTheDocument();

    const first = within(nav).getByRole('button', { name: 'First' });
    const previous = within(nav).getByRole('button', { name: 'Previous' });
    const next = within(nav).getByRole('button', { name: 'Next' });
    const last = within(nav).getByRole('button', { name: 'Last' });
    expect(first).toHaveAttribute('aria-disabled', 'true');
    expect(previous).toHaveAttribute('aria-disabled', 'true');
    expect(next).toHaveAttribute('aria-disabled', 'false');
    expect(last).toHaveAttribute('aria-disabled', 'false');

    await userEvent.click(first);
    await userEvent.click(previous);
    expect(pagination.setPage).not.toHaveBeenCalled();

    await userEvent.click(next);
    expect(pagination.setPage).toHaveBeenLastCalledWith(2);
    await userEvent.click(last);
    expect(pagination.setPage).toHaveBeenLastCalledWith(3);
  });

  it('disables Next/Last on the last page and works by keyboard', async () => {
    const user = userEvent.setup();
    const pagination = makeControls({ page: 3 });
    renderTable({ data: pageOf(ROWS, 53, 3), pagination });
    const nav = screen.getByRole('navigation', { name: 'Things pagination' });
    const next = within(nav).getByRole('button', { name: 'Next' });
    expect(next).toHaveAttribute('aria-disabled', 'true');
    expect(within(nav).getByRole('button', { name: 'Last' })).toHaveAttribute(
      'aria-disabled',
      'true',
    );

    // Disabled-by-ARIA buttons stay focusable but do nothing.
    next.focus();
    expect(next).toHaveFocus();
    await user.keyboard('{Enter}');
    expect(pagination.setPage).not.toHaveBeenCalled();

    within(nav).getByRole('button', { name: 'Previous' }).focus();
    await user.keyboard('{Enter}');
    expect(pagination.setPage).toHaveBeenLastCalledWith(2);
    within(nav).getByRole('button', { name: 'First' }).focus();
    await user.keyboard(' ');
    expect(pagination.setPage).toHaveBeenLastCalledWith(1);
  });

  it('offers only preset page sizes within 1..500', async () => {
    const pagination = makeControls();
    renderTable({ pagination });
    const select = screen.getByRole('combobox', { name: 'Rows per page' });
    const sizes = within(select)
      .getAllByRole('option')
      .map((option) => Number((option as HTMLOptionElement).value));
    expect(sizes).toEqual([25, 50, 100, 250, 500]);
    expect(select).toHaveValue('25');

    await userEvent.selectOptions(select, '100');
    expect(pagination.setPageSize).toHaveBeenCalledWith(100);
  });

  it('shows a non-preset page size from the URL as the current one', () => {
    renderTable({ pagination: makeControls({ page_size: 30 }) });
    const select = screen.getByRole('combobox', { name: 'Rows per page' });
    expect(select).toHaveValue('30');
    expect(within(select).getAllByRole('option')).toHaveLength(6);
  });

  it('moves to the last page, once, when the page is past the end', () => {
    const pagination = makeControls({ page: 9 });
    const { rerender } = renderTable({
      data: pageOf([], 53, 9),
      pagination,
    });
    expect(pagination.setPage).toHaveBeenCalledTimes(1);
    expect(pagination.setPage).toHaveBeenCalledWith(3, { replace: true });
    // Neither an empty state nor a misleading range while it recovers.
    expect(screen.queryByText('Nothing to show')).not.toBeInTheDocument();
    expect(screen.queryByText('No results')).not.toBeInTheDocument();

    // Re-rendering with the same response does not ask again.
    rerender(tableElement({ data: pageOf([], 53, 9), pagination }));
    expect(pagination.setPage).toHaveBeenCalledTimes(1);
  });

  it('does not treat a kept previous page as out of range', () => {
    // The response still belongs to page 1; page 9 is being fetched.
    const pagination = makeControls({ page: 9 });
    renderTable({ data: pageOf([], 53, 1), pagination, isFetching: true });
    expect(pagination.setPage).not.toHaveBeenCalled();
  });

  it('does not recover on an empty list', () => {
    const pagination = makeControls({ page: 9 });
    renderTable({ data: pageOf([], 0, 9), pagination });
    expect(pagination.setPage).not.toHaveBeenCalled();
    expect(screen.getByText('Nothing to show')).toBeInTheDocument();
  });
});

describe('PaginatedTable: toolbar', () => {
  it('hides and shows columns from the visibility menu', async () => {
    const user = userEvent.setup();
    const pagination = makeControls();
    renderTable({ pagination });
    expect(
      screen.queryByRole('columnheader', { name: 'Extra' }),
    ).not.toBeInTheDocument();

    const trigger = screen.getByRole('button', { name: 'Columns' });
    expect(trigger).toHaveAttribute('aria-expanded', 'false');
    await user.click(trigger);
    expect(trigger).toHaveAttribute('aria-expanded', 'true');

    const group = screen.getByRole('group', { name: 'Visible columns' });
    // A non-hideable column is listed but locked.
    expect(within(group).getByRole('checkbox', { name: 'Name' })).toBeDisabled();
    expect(
      within(group).getByRole('checkbox', { name: 'Extra' }),
    ).not.toBeChecked();

    await user.click(within(group).getByRole('checkbox', { name: 'Extra' }));
    expect(screen.getByRole('columnheader', { name: 'Extra' })).toBeVisible();
    expect(screen.getByText('extra-r2')).toBeInTheDocument();

    await user.click(within(group).getByRole('checkbox', { name: 'Note' }));
    expect(
      screen.queryByRole('columnheader', { name: 'Note' }),
    ).not.toBeInTheDocument();
    expect(screen.queryByText('second')).not.toBeInTheDocument();

    // Sort state is untouched by visibility changes.
    expect(
      screen.getByRole('columnheader', { name: /Name/ }),
    ).toHaveAttribute('aria-sort', 'ascending');
    expect(pagination.toggleSort).not.toHaveBeenCalled();
    expect(pagination.setPage).not.toHaveBeenCalled();

    await user.keyboard('{Escape}');
    expect(trigger).toHaveAttribute('aria-expanded', 'false');
    expect(trigger).toHaveFocus();
  });

  it('toggles compact density', async () => {
    renderTable();
    const toggle = screen.getByRole('button', { name: 'Compact rows' });
    expect(toggle).toHaveAttribute('aria-pressed', 'false');
    const cell = screen.getByRole('cell', { name: 'Bravo' });
    expect(cell).toHaveClass('py-2.5');

    await userEvent.click(toggle);
    expect(toggle).toHaveAttribute('aria-pressed', 'true');
    expect(cell).toHaveClass('py-1');
  });

  it('commits the search text once, after typing pauses', async () => {
    const onChange = vi.fn<(text: string) => void>();
    renderTable({
      search: { label: 'Search things', value: '', onChange, delayMs: 50 },
    });
    // On the fake clock no pause can open between two keys, however slow
    // the machine: the debounce elapses only when the test says so.
    const { user, advance } = installFakeTime();
    await user.type(
      screen.getByRole('searchbox', { name: 'Search things' }),
      'alpha',
    );
    expect(onChange).not.toHaveBeenCalled();
    await advance(49);
    expect(onChange).not.toHaveBeenCalled();
    await advance(1);
    expect(onChange).toHaveBeenCalledTimes(1);
    expect(onChange).toHaveBeenCalledWith('alpha');
    // Nothing follows later.
    await advance(1000);
    expect(onChange).toHaveBeenCalledTimes(1);
  });
});

describe('PaginatedTable: row actions', () => {
  it('opens a row on click, but not from a control inside it', async () => {
    const user = userEvent.setup();
    const onRowClick = vi.fn<(row: Row) => void>();
    renderTable({ onRowClick, copyAction: { getValue: (row) => row.id } });

    await user.click(screen.getByRole('cell', { name: 'Charlie' }));
    expect(onRowClick).toHaveBeenCalledTimes(1);
    expect(onRowClick).toHaveBeenCalledWith(ROWS[1]);

    await user.click(screen.getByRole('button', { name: 'Copy ID r3' }));
    expect(onRowClick).toHaveBeenCalledTimes(1);
  });

  it('copies the row id to the clipboard and confirms it', async () => {
    const user = userEvent.setup();
    renderTable({ copyAction: { getValue: (row) => row.id } });
    expect(screen.getAllByRole('columnheader')).toHaveLength(4);

    await user.click(screen.getByRole('button', { name: 'Copy ID r1' }));
    expect(await screen.findByText('Copied r1')).toBeInTheDocument();
    await expect(navigator.clipboard.readText()).resolves.toBe('r1');
    expect(screen.getByRole('button', { name: 'Copy ID r1' })).toHaveTextContent(
      'Copied',
    );
  });
});
