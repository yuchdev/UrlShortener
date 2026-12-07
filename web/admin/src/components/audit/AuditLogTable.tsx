import type { ReactNode } from 'react';

import type { ApiError } from '../../api/apiClient';
import type { PaginationControls } from '../../hooks/usePagination';
import {
  AUDIT_LOG_PAGINATION,
  isUnauthenticatedSource,
  type AuditLogEntry,
} from '../../model/auditLog';
import { toDisplayText } from '../../model/displayText';
import type { PageResponse } from '../../model/pagination';
import { ServerTimestamp } from '../analytics/ServerTimestamp';
import { StatusBadge } from '../analytics/StatusBadge';
import { PaginatedTable, type TableColumn } from '../tables/PaginatedTable';
import { CopyButton, UntrustedText } from '../ui/UntrustedText';

/** Props of {@link AuditLogTable}. */
export interface AuditLogTableProps {
  /** The server's page, unchanged; `undefined` while the first one loads. */
  data: PageResponse<AuditLogEntry> | undefined;
  /** The failure of the latest request, if any. */
  error: ApiError | null;
  /** A request is in flight. */
  isFetching: boolean;
  /** Repeats the request. */
  onRetry: () => void;
  /** Pagination state and transitions, from `usePagination`. */
  pagination: Pick<
    PaginationControls<never>,
    'pageRequest' | 'setPage' | 'setPageSize' | 'toggleSort'
  >;
  /** Whether a filter is applied (words the empty state). */
  filtered: boolean;
  /** Extra toolbar controls (the page's "Refresh"). */
  toolbarActions?: ReactNode;
}

/** Shown for an optional value the row does not have. */
function Absent({ meaning }: { meaning: string }) {
  return (
    <span className="text-slate-500">
      <span aria-hidden="true">—</span>
      <span className="sr-only">{meaning}</span>
    </span>
  );
}

function optionalText(
  value: string | undefined,
  meaning: string,
  className = 'font-mono',
) {
  return value === undefined || value === '' ? (
    <Absent meaning={meaning} />
  ) : (
    <UntrustedText value={value} className={className} />
  );
}

const COLUMNS: readonly TableColumn<AuditLogEntry>[] = [
  {
    id: 'occurred_at',
    header: 'Time',
    hideable: false,
    cell: (row) => <ServerTimestamp value={row.occurred_at} emptyText="—" />,
  },
  {
    id: 'console_user',
    header: 'Console User',
    // For a row written before authentication the name is whatever the
    // caller typed: it is marked so it is not read as an identity.
    cell: (row) => (
      <span className="inline-flex flex-wrap items-center gap-2">
        {optionalText(row.console_user, 'No console user recorded', '')}
        {isUnauthenticatedSource(row) && (
          <span title="This name was supplied by an unauthenticated caller. It is not a verified console user.">
            <StatusBadge tone="warning">Unverified name</StatusBadge>
          </span>
        )}
      </span>
    ),
  },
  {
    id: 'transport',
    header: 'Transport',
    cell: (row) => <UntrustedText value={row.transport} />,
  },
  {
    id: 'action',
    header: 'Action',
    cell: (row) => <UntrustedText value={row.action} className="font-mono" />,
  },
  {
    id: 'target_type',
    header: 'Target Type',
    cell: (row) => optionalText(row.target_type, 'No target type'),
  },
  {
    id: 'target_id',
    header: 'Target ID',
    cell: (row) => optionalText(row.target_id, 'No target ID'),
  },
  {
    id: 'result',
    header: 'Result',
    cell: (row) => <UntrustedText value={row.result} />,
  },
  {
    id: 'source',
    header: 'Source',
    // Presence only. The peer's keyed hash never leaves the server, and
    // nothing here shows, shortens or reconstructs an address.
    cell: (row) =>
      row.source_present ? (
        <StatusBadge tone="info">Network peer recorded</StatusBadge>
      ) : (
        <Absent meaning="No network peer recorded" />
      ),
  },
  {
    id: 'fields',
    header: 'Fields',
    // Argument NAMES, as text; a row never carries a value.
    cell: (row) =>
      row.fields === undefined || row.fields.length === 0 ? (
        <Absent meaning="No fields" />
      ) : (
        <ul aria-label="Field names" className="flex flex-wrap gap-1">
          {row.fields.map((name, index) => (
            <li
              // Names may repeat; the position tells them apart.
              key={`${String(index)}:${name}`}
              className="rounded bg-slate-100 px-1.5 py-0.5 font-mono text-xs"
            >
              <UntrustedText value={name} truncate={false} />
            </li>
          ))}
        </ul>
      ),
  },
  {
    id: 'request_id',
    header: 'Request ID',
    cell: (row) =>
      row.request_id === undefined || row.request_id === '' ? (
        <Absent meaning="No request ID" />
      ) : (
        <span className="inline-flex items-center gap-1">
          <UntrustedText value={row.request_id} className="font-mono" />
          <CopyButton
            value={row.request_id}
            label={`Copy request ID ${toDisplayText(row.request_id)}`}
          />
        </span>
      ),
  },
];

// A row has no id of its own (the projection carries none), so each row
// object gets a key the first time it is rendered and keeps it for as long
// as the response that holds it is alive.
const rowKeys = new WeakMap<AuditLogEntry, string>();
let nextRowKey = 0;

function rowId(row: AuditLogEntry): string {
  let key = rowKeys.get(row);
  if (key === undefined) {
    nextRowKey += 1;
    key = `audit-row-${String(nextRowKey)}`;
    rowKeys.set(row, key);
  }
  return key;
}

/**
 * The audit-log table: `Time, Console User, Transport, Action, Target
 * Type, Target ID, Result, Source, Fields, Request ID`, in the server's
 * order (newest first; no column sorts), server-paginated.
 *
 * Every cell that is not a fixed marker goes through `UntrustedText`:
 * always a text node, with control and bidi characters made visible - the
 * rows hold caller-supplied strings (a failed sign-in's username, argument
 * names). Rows from an unauthenticated source carry an "Unverified name"
 * mark next to the name; a row without a name (a refused anonymous
 * request) shows an em-dash there. `Source` states presence only, `Fields` lists
 * names only, an absent optional value is an em-dash (never `null`), and
 * the request id can be copied exactly as sent.
 */
export function AuditLogTable({
  data,
  error,
  isFetching,
  onRetry,
  pagination,
  filtered,
  toolbarActions,
}: AuditLogTableProps) {
  return (
    <PaginatedTable
      label="Audit log"
      columns={COLUMNS}
      data={data}
      error={error}
      isFetching={isFetching}
      onRetry={onRetry}
      getRowId={rowId}
      pagination={pagination}
      sortFields={AUDIT_LOG_PAGINATION.sortFields}
      toolbarActions={toolbarActions}
      emptyTitle={filtered ? 'No matching audit entries' : 'No audit entries'}
      emptyDescription={
        filtered
          ? 'Nothing in the selected time range matches the filters. Filters match exactly.'
          : 'Nothing was recorded in the selected time range.'
      }
    />
  );
}
