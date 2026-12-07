import { useLinkEvents } from '../../hooks/useLinkAnalytics';
import {
  parseStatusCode,
  STATUS_CODE_RANGE,
  type LinkEventRow,
} from '../../model/linkAnalytics';
import {
  PaginatedTable,
  type TableColumn,
} from '../tables/PaginatedTable';
import { DebouncedInput, type DraftResult } from '../ui/DebouncedInput';
import { UntrustedText } from '../ui/UntrustedText';
import { ServerTimestamp } from './ServerTimestamp';

function text(value: string | null) {
  // Text only (T-160): never a link, never HTML.
  return value === null || value === '' ? (
    <span className="text-slate-500">—</span>
  ) : (
    <UntrustedText value={value} />
  );
}

// Exactly the six keys of the projection; there is no visitor identifier
// column (ADR 0004 §11: `client_id_hash` is not returned and not shown).
const COLUMNS: readonly TableColumn<LinkEventRow>[] = [
  {
    id: 'occurred_at',
    header: 'Time',
    hideable: false,
    cell: (row) => <ServerTimestamp value={row.occurred_at} />,
  },
  {
    id: 'status_code',
    header: 'Status',
    align: 'right',
    cell: (row) => String(row.status_code),
  },
  { id: 'domain', header: 'Domain', cell: (row) => text(row.domain) },
  {
    // The origin only (`https://news.example`): the server keeps no path.
    id: 'referrer',
    header: 'Referring site',
    cell: (row) => text(row.referrer),
  },
  {
    id: 'user_agent',
    header: 'User agent',
    cell: (row) => text(row.user_agent),
  },
  {
    id: 'event_id',
    header: 'Event ID',
    defaultHidden: true,
    cell: (row) => <UntrustedText value={String(row.event_id)} />,
  },
];

const NO_SORT: readonly never[] = [];

function getRowId(row: LinkEventRow): string {
  return String(row.event_id);
}

function parseStatusDraft(draft: string): DraftResult {
  const value = draft.trim();
  if (value === '' || parseStatusCode(value) !== undefined) {
    return { ok: true, value };
  }
  return {
    ok: false,
    message: `Enter a status code from ${String(STATUS_CODE_RANGE.min)} to ${String(STATUS_CODE_RANGE.max)}.`,
  };
}

/** Props of {@link RecentRedirectEventsTable}. */
export interface RecentRedirectEventsTableProps {
  /** A valid slug. */
  slug: string;
}

/**
 * Recent redirect events of one link for the global time range
 * (`GET .../{slug}/events`): newest first - the route offers no other
 * order, so no column is sortable - server-paginated, with an exact
 * status-code filter kept in the URL (`ev_status`).
 */
export function RecentRedirectEventsTable({
  slug,
}: RecentRedirectEventsTableProps) {
  const { pagination, statusCode, setStatusCode, query } = useLinkEvents(slug);
  return (
    <PaginatedTable
      label="Recent redirect events"
      columns={COLUMNS}
      data={query.data}
      error={query.error}
      isFetching={query.isFetching}
      onRetry={() => {
        void query.refetch();
      }}
      getRowId={getRowId}
      pagination={pagination}
      sortFields={NO_SORT}
      toolbarActions={
        <div className="w-44">
          <DebouncedInput
            label="Status code"
            inputMode="numeric"
            maxLength={3}
            autoComplete="off"
            value={statusCode === undefined ? '' : String(statusCode)}
            parse={parseStatusDraft}
            onCommit={(value) => {
              setStatusCode(parseStatusCode(value));
            }}
          />
        </div>
      }
      emptyTitle={
        statusCode === undefined
          ? 'No redirect events in this range'
          : 'No matching redirect events'
      }
      emptyDescription="Events are listed newest first."
    />
  );
}
