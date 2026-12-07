import {
  columnVisibilityFeature,
  tableFeatures,
  useTable,
  type ColumnDef,
  type ColumnVisibilityState,
} from '@tanstack/react-table';
import {
  useEffect,
  useId,
  useMemo,
  useState,
  type MouseEvent,
  type ReactNode,
} from 'react';

import type { ApiError } from '../../api/apiClient';
import { describeApiError } from '../../api/queryApi';
import type { PaginationControls } from '../../hooks/usePagination';
import {
  pageCount,
  PAGE_SIZE_OPTIONS,
  type PageResponse,
} from '../../model/pagination';
import { Button } from '../ui/Button';
import { cn } from '../ui/cn';
import { EmptyState } from '../ui/EmptyState';
import { ErrorState } from '../ui/ErrorState';
import { Spinner } from '../ui/Spinner';
import {
  TableToolbar,
  type TableDensity,
  type TableSearch,
} from './TableToolbar';

/** A table row: any object (an API item as the server sent it). */
export type TableItem = object;

/**
 * One column of a {@link PaginatedTable}.
 *
 * @typeParam TItem The row type; `cell` and `title` are typed against it.
 */
export interface TableColumn<TItem extends TableItem> {
  /**
   * Column id. The column is sortable exactly when this id is one of the
   * table's `sortFields` (the list's server-side `sort_by` allowlist).
   */
  id: string;
  /** Header text. */
  header: string;
  /**
   * Renders the cell. Return text or React nodes; they are rendered as
   * text nodes, never as HTML. Render server values as they were sent.
   */
  cell: (item: TItem) => ReactNode;
  /**
   * Full text for the cell's `title` tooltip. Defaults to the cell content
   * when that is a plain string.
   */
  title?: (item: TItem) => string | undefined;
  /** Cuts long content with an ellipsis (the full text goes to `title`). */
  truncate?: boolean;
  /** Text alignment. Defaults to `left`. */
  align?: 'left' | 'right';
  /** `false` keeps the column out of the visibility menu. Default `true`. */
  hideable?: boolean;
  /** Starts hidden until enabled in the visibility menu. */
  defaultHidden?: boolean;
}

/** The "copy ID" row action of a {@link PaginatedTable}. */
export interface TableCopyAction<TItem extends TableItem> {
  /** Button text. Defaults to "Copy ID". */
  label?: string;
  /** The text to copy for a row. */
  getValue: (item: TItem) => string;
}

/**
 * Props of {@link PaginatedTable}.
 *
 * @typeParam TItem The row type.
 * @typeParam TSort The sort fields the list allows.
 */
export interface PaginatedTableProps<
  TItem extends TableItem,
  TSort extends string,
> {
  /** Accessible name of the table (caption and region label). */
  label: string;
  /** Column definitions, in display order. Pass a stable reference. */
  columns: readonly TableColumn<TItem>[];
  /**
   * The server's page, unchanged (`usePagedQuery().data`). `undefined`
   * while the first page loads. The table shows exactly these items in
   * this order: it never sorts, filters or slices them.
   */
  data: PageResponse<TItem> | undefined;
  /**
   * The failure of the latest request, if any (`usePagedQuery().error`).
   * Shown above the rows when there are rows to keep.
   */
  error?: ApiError | null;
  /** A request is in flight (`usePagedQuery().isFetching`). */
  isFetching?: boolean;
  /** Repeats the request; offered only for a retryable error. */
  onRetry?: () => void;
  /** Stable, unique key of a row. */
  getRowId: (item: TItem) => string;
  /** Pagination state and transitions, from `usePagination`. */
  pagination: Pick<
    PaginationControls<TSort>,
    'pageRequest' | 'setPage' | 'setPageSize' | 'toggleSort'
  >;
  /** The list's `sort_by` allowlist (the one given to `usePagination`). */
  sortFields: readonly TSort[];
  /** Debounced search field shown in the toolbar. */
  search?: TableSearch;
  /** Extra toolbar controls. */
  toolbarActions?: ReactNode;
  /** Headline of the empty state. */
  emptyTitle?: string;
  /** Detail text of the empty state. */
  emptyDescription?: string;
  /** Action shown in the empty state, e.g. a "Clear filters" button. */
  emptyAction?: ReactNode;
  /**
   * Pointer shortcut for opening a row. Not reachable by keyboard: also
   * give one column a link or button to the same destination.
   */
  onRowClick?: (item: TItem) => void;
  /** Adds a trailing "copy ID" action to every row. */
  copyAction?: TableCopyAction<TItem>;
  /**
   * Further controls for a row (links, buttons), rendered in the trailing
   * "Actions" cell before the copy action. Every control must be
   * keyboard-operable and carry an accessible name that tells rows apart.
   */
  rowActions?: (item: TItem) => ReactNode;
  /** Initial row density. Defaults to `comfortable`. */
  defaultDensity?: TableDensity;
}

const features = tableFeatures({ columnVisibilityFeature });
type Features = typeof features;

const NO_ITEMS: never[] = [];

const SELECT_CLASS =
  'rounded-md border border-slate-300 bg-white px-2 py-1.5 text-sm ' +
  'text-slate-900 focus-visible:outline-2 focus-visible:outline-offset-1 ' +
  'focus-visible:outline-sky-600';

const INTERACTIVE_SELECTOR = 'a, button, input, select, textarea, label';

function CellContent<TItem extends TableItem>({
  column,
  item,
}: {
  column: TableColumn<TItem>;
  item: TItem;
}) {
  const content = column.cell(item);
  if (column.truncate !== true) {
    return <>{content}</>;
  }
  const title =
    column.title?.(item) ?? (typeof content === 'string' ? content : undefined);
  return (
    <span className="block max-w-xs truncate" title={title}>
      {content}
    </span>
  );
}

function initialVisibility<TItem extends TableItem>(
  columns: readonly TableColumn<TItem>[],
): ColumnVisibilityState {
  const state: ColumnVisibilityState = {};
  for (const column of columns) {
    if (column.defaultHidden === true && column.hideable !== false) {
      state[column.id] = false;
    }
  }
  return state;
}

/**
 * The one table every admin list renders through.
 *
 * Server-driven: pagination and sorting are requests (through the
 * `pagination` controls, i.e. URL state), and the rows are rendered exactly
 * as the server returned them. A column is sortable only when its id is in
 * `sortFields`. Shows distinct first-load, background-refresh, empty and
 * error states; the previous page stays on screen (marked `aria-busy`)
 * while the next one loads, so focus is never lost to a re-mount.
 *
 * A failed request never blanks rows that can still be useful: when a
 * background refetch fails the query keeps its data, and when a new request
 * (next page, changed sort or filter) fails with an error a retry can fix
 * (`rate_limited`, network, 5xx) the rows shown before stay, dimmed and
 * labelled "earlier results", under the error panel with its request id
 * and "Try again". A non-retryable failure (`invalid_request`, ...) shows
 * the error alone, since those rows do not answer the request.
 *
 * When the server reports that the requested page lies beyond the last one
 * (e.g. after a filter narrowed the list), the table moves to the last page
 * by replacing the history entry.
 *
 * The table library is an implementation detail of this component; pages
 * pass {@link TableColumn} definitions and never import it.
 *
 * @typeParam TItem The row type.
 * @typeParam TSort The sort fields the list allows.
 */
export function PaginatedTable<
  TItem extends TableItem,
  TSort extends string,
>({
  label,
  columns,
  data: currentData,
  error = null,
  isFetching = false,
  onRetry,
  getRowId,
  pagination,
  sortFields,
  search,
  toolbarActions,
  emptyTitle = 'Nothing to show',
  emptyDescription,
  emptyAction,
  onRowClick,
  copyAction,
  rowActions,
  defaultDensity = 'comfortable',
}: PaginatedTableProps<TItem, TSort>) {
  const { pageRequest, setPage, setPageSize, toggleSort } = pagination;
  const pageSizeId = useId();
  const [density, setDensity] = useState<TableDensity>(defaultDensity);
  const [columnVisibility, setColumnVisibility] =
    useState<ColumnVisibilityState>(() => initialVisibility(columns));
  const [copied, setCopied] = useState<string | null>(null);

  // The last page that was on screen. When a *different* request (next
  // page, changed sort or filter) fails, the query has no data of its own;
  // for a failure that a retry can fix (`rate_limited`, network, 5xx) the
  // rows already on screen stay there, marked stale, instead of the table
  // going blank. Recorded during render (React's "derive state from props"
  // pattern), so there is no extra paint.
  const [lastData, setLastData] = useState(currentData);
  if (currentData !== undefined && currentData !== lastData) {
    setLastData(currentData);
  }
  const described = error === null ? null : describeApiError(error);
  const stale =
    currentData === undefined &&
    lastData !== undefined &&
    lastData.items.length > 0 &&
    described?.retryable === true;
  const data = currentData ?? (stale ? lastData : undefined);

  const columnDefs = useMemo<ColumnDef<Features, TItem>[]>(
    () =>
      columns.map((column) => ({
        id: column.id,
        header: column.header,
        enableHiding: column.hideable !== false,
        cell: (context) => (
          <CellContent column={column} item={context.row.original} />
        ),
      })),
    [columns],
  );
  const columnById = useMemo(
    () => new Map(columns.map((column) => [column.id, column])),
    [columns],
  );

  const table = useTable({
    features,
    columns: columnDefs,
    data: data?.items ?? NO_ITEMS,
    getRowId,
    state: { columnVisibility },
    onColumnVisibilityChange: setColumnVisibility,
  });

  const total = data?.total ?? 0;
  const itemCount = data?.items.length ?? 0;
  const lastPage = pageCount(total, pageRequest.page_size);
  const currentPage = pageRequest.page;

  // The response answers the current request (not a kept previous page),
  // yet holds nothing although the list is not empty: the page is past the
  // end. The target is always lower than the current page, so this cannot
  // loop.
  const recoverTo =
    data !== undefined &&
    !stale &&
    data.page === pageRequest.page &&
    data.page_size === pageRequest.page_size &&
    itemCount === 0 &&
    total > 0 &&
    lastPage < pageRequest.page
      ? lastPage
      : undefined;
  useEffect(() => {
    if (recoverTo !== undefined) {
      setPage(recoverTo, { replace: true });
    }
  }, [recoverTo, setPage]);

  const firstLoad = data === undefined && error === null;
  const recovering = recoverTo !== undefined;
  const busy = isFetching || recovering;

  const firstIndex = data === undefined ? 0 : (data.page - 1) * data.page_size;
  let summary = '';
  if (data !== undefined && !recovering) {
    summary =
      itemCount === 0
        ? 'No results'
        : `Showing ${String(firstIndex + 1)}–${String(firstIndex + itemCount)} of ${String(total)}`;
    if (stale) {
      summary = `${summary} (earlier results)`;
    }
  }

  const pageSizes: number[] = [...PAGE_SIZE_OPTIONS];
  if (!pageSizes.includes(pageRequest.page_size)) {
    pageSizes.push(pageRequest.page_size);
    pageSizes.sort((left, right) => left - right);
  }

  const atFirst = currentPage <= 1;
  const atLast = currentPage >= lastPage;
  const pageButton = (text: string, target: number, disabled: boolean) => (
    <Button
      variant="secondary"
      size="sm"
      // Not `disabled`: a button that disables itself while focused drops
      // keyboard focus. It stays focusable and ignores activation.
      aria-disabled={disabled}
      onClick={() => {
        if (!disabled) {
          setPage(target);
        }
      }}
    >
      {text}
    </Button>
  );

  const copyValue = (value: string) => {
    void (async () => {
      try {
        await navigator.clipboard.writeText(value);
        setCopied(value);
      } catch {
        setCopied(null);
      }
    })();
  };

  const handleRowClick = (event: MouseEvent<HTMLElement>, item: TItem) => {
    if (
      onRowClick === undefined ||
      (event.target instanceof Element &&
        event.target.closest(INTERACTIVE_SELECTOR) !== null)
    ) {
      return;
    }
    onRowClick(item);
  };

  const cellPadding = density === 'compact' ? 'px-3 py-1' : 'px-3 py-2.5';
  const copyLabel = copyAction?.label ?? 'Copy ID';
  const hasActions = copyAction !== undefined || rowActions !== undefined;

  return (
    <section aria-label={label} className="flex flex-col gap-3">
      <TableToolbar
        search={search}
        columns={table.getAllLeafColumns().map((column) => ({
          id: column.id,
          label: columnById.get(column.id)?.header ?? column.id,
          visible: column.getIsVisible(),
          canHide: column.getCanHide(),
        }))}
        onToggleColumn={(id, visible) => {
          table.getColumn(id)?.toggleVisibility(visible);
        }}
        density={density}
        onDensityChange={setDensity}
      >
        {toolbarActions}
      </TableToolbar>

      {described !== null && (
        <ErrorState
          title={described.title}
          message={described.message}
          requestId={described.requestId}
          onRetry={described.retryable ? onRetry : undefined}
        />
      )}
      {described !== null && data === undefined && currentPage > 1 && (
        <div className="flex justify-center">
          <Button
            variant="secondary"
            size="sm"
            onClick={() => {
              setPage(1);
            }}
          >
            Go to first page
          </Button>
        </div>
      )}

      {firstLoad && (
        <div className="flex justify-center rounded-lg border border-slate-200 bg-white px-6 py-10">
          <Spinner label={`Loading ${label}`} />
        </div>
      )}

      {data !== undefined && itemCount === 0 && !recovering && (
        <EmptyState
          title={emptyTitle}
          description={emptyDescription}
          action={emptyAction}
        />
      )}

      {data !== undefined && itemCount > 0 && (
        <div className="overflow-x-auto rounded-lg border border-slate-200 bg-white">
          <table
            aria-label={label}
            aria-busy={busy}
            data-stale={stale ? 'true' : undefined}
            className={cn(
              'w-full border-collapse text-left text-sm text-slate-800',
              (busy || stale) && 'opacity-60',
            )}
          >
            <caption className="sr-only">{label}</caption>
            <thead className="border-b border-slate-200 bg-slate-50 text-xs font-semibold text-slate-600">
              {table.getHeaderGroups().map((group) => (
                <tr key={group.id}>
                  {group.headers.map((header) => {
                    const column = columnById.get(header.column.id);
                    const sortField = sortFields.find(
                      (field) => field === header.column.id,
                    );
                    const sorted =
                      sortField !== undefined &&
                      pageRequest.sort_by === sortField
                        ? pageRequest.sort_direction
                        : undefined;
                    let ariaSort:
                      | 'ascending'
                      | 'descending'
                      | 'none'
                      | undefined;
                    let indicator = '↕';
                    if (sortField !== undefined) {
                      ariaSort = 'none';
                      if (sorted === 'asc') {
                        ariaSort = 'ascending';
                        indicator = '▲';
                      } else if (sorted === 'desc') {
                        ariaSort = 'descending';
                        indicator = '▼';
                      }
                    }
                    return (
                      <th
                        key={header.id}
                        scope="col"
                        aria-sort={ariaSort}
                        className={cn(
                          cellPadding,
                          'whitespace-nowrap',
                          column?.align === 'right' && 'text-right',
                        )}
                      >
                        {sortField === undefined ? (
                          <table.FlexRender header={header} />
                        ) : (
                          <button
                            type="button"
                            className="inline-flex items-center gap-1 rounded font-semibold hover:text-slate-900 focus-visible:outline-2 focus-visible:outline-offset-2 focus-visible:outline-sky-600"
                            onClick={() => {
                              toggleSort(sortField);
                            }}
                          >
                            <table.FlexRender header={header} />
                            <span aria-hidden="true">{indicator}</span>
                          </button>
                        )}
                      </th>
                    );
                  })}
                  {hasActions && (
                    <th scope="col" className={cellPadding}>
                      <span
                        className={rowActions === undefined ? 'sr-only' : ''}
                      >
                        Actions
                      </span>
                    </th>
                  )}
                </tr>
              ))}
            </thead>
            <tbody className="divide-y divide-slate-100">
              {table.getRowModel().rows.map((row) => (
                <tr
                  key={row.id}
                  className={cn(
                    'hover:bg-slate-50',
                    onRowClick !== undefined && 'cursor-pointer',
                  )}
                  onClick={
                    onRowClick === undefined
                      ? undefined
                      : (event) => {
                          handleRowClick(event, row.original);
                        }
                  }
                >
                  {row.getVisibleCells().map((cell) => (
                    <td
                      key={cell.id}
                      className={cn(
                        cellPadding,
                        'align-top',
                        columnById.get(cell.column.id)?.align === 'right' &&
                          'text-right tabular-nums',
                      )}
                    >
                      <table.FlexRender cell={cell} />
                    </td>
                  ))}
                  {hasActions && (
                    <td
                      className={cn(
                        cellPadding,
                        'text-right align-top whitespace-nowrap',
                      )}
                    >
                      {rowActions?.(row.original)}
                      {copyAction !== undefined && (
                      <Button
                        variant="ghost"
                        size="sm"
                        aria-label={`${copyLabel} ${copyAction.getValue(row.original)}`}
                        onClick={() => {
                          copyValue(copyAction.getValue(row.original));
                        }}
                      >
                        {copied === copyAction.getValue(row.original)
                          ? 'Copied'
                          : copyLabel}
                      </Button>
                      )}
                    </td>
                  )}
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}

      <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
        <p
          role="status"
          aria-live="polite"
          aria-atomic="true"
          className="text-sm text-slate-600"
        >
          {summary}
        </p>
        {data !== undefined && isFetching && (
          <Spinner label={`Updating ${label}`} className="h-4 w-4" />
        )}
        {data !== undefined && (
          <div className="ml-auto flex flex-wrap items-center gap-x-4 gap-y-2">
            <div className="flex items-center gap-2">
              <label
                htmlFor={pageSizeId}
                className="text-sm font-medium text-slate-600"
              >
                Rows per page
              </label>
              <select
                id={pageSizeId}
                className={SELECT_CLASS}
                value={pageRequest.page_size}
                onChange={(event) => {
                  setPageSize(Number(event.target.value));
                }}
              >
                {pageSizes.map((size) => (
                  <option key={size} value={size}>
                    {size}
                  </option>
                ))}
              </select>
            </div>
            <nav
              aria-label={`${label} pagination`}
              className="flex items-center gap-1"
            >
              {pageButton('First', 1, atFirst)}
              {pageButton('Previous', currentPage - 1, atFirst)}
              <span className="px-2 text-sm text-slate-700">
                Page {currentPage} of {lastPage}
              </span>
              {pageButton('Next', currentPage + 1, atLast)}
              {pageButton('Last', lastPage, atLast)}
            </nav>
          </div>
        )}
      </div>
      <p className="sr-only" aria-live="polite">
        {copied === null ? '' : `Copied ${copied}`}
      </p>
    </section>
  );
}
