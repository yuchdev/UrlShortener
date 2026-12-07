import { useState } from 'react';

import {
  AdminOnlyPage,
  isAccessDenied,
  useReportDenied,
} from '../components/admin/AdminOnlyPage';
import { AuditFilterBar } from '../components/audit/AuditFilterBar';
import { AuditLogTable } from '../components/audit/AuditLogTable';
import { Button } from '../components/ui/Button';
import { useAuditLog } from '../hooks/useAuditLog';

interface ContentProps {
  /** Reports a `403 not_authorized`; see `AdminOnlyPage`. */
  onDenied: () => void;
}

function AuditLogContent({ onDenied }: ContentProps) {
  const { pagination, filters, query } = useAuditLog();
  const { data, error, isFetching, refetch } = query;
  const [announcement, setAnnouncement] = useState('');
  const filtered = Object.keys(filters.filters).length > 0;

  useReportDenied(error, onDenied);

  const refresh = () => {
    if (isFetching) {
      return;
    }
    setAnnouncement('');
    void refetch().then((result) => {
      setAnnouncement(
        result.error === null
          ? 'Audit log refreshed.'
          : 'Refreshing the audit log failed.',
      );
    });
  };

  return (
    <div className="flex flex-col gap-4">
      <div className="flex flex-wrap items-center gap-3">
        <h1 className="text-xl font-semibold text-slate-900">Audit Log</h1>
        <p className="text-sm text-slate-600">
          Newest first. The list changes only when you refresh it.
        </p>
      </div>
      <AuditFilterBar controls={filters} />
      <p className="sr-only" role="status" aria-live="polite">
        {announcement}
      </p>
      <AuditLogTable
        data={data}
        error={isAccessDenied(error) ? null : error}
        isFetching={isFetching}
        onRetry={() => {
          void refetch();
        }}
        pagination={pagination}
        filtered={filtered}
        toolbarActions={
          <Button
            variant="secondary"
            size="sm"
            aria-disabled={isFetching}
            onClick={refresh}
          >
            Refresh
          </Button>
        }
      />
    </div>
  );
}

/**
 * Audit log (`/admin/audit-log`): the console's single audit trail, read
 * through `audit.list`.
 *
 * Admin-only (`AdminOnlyPage`): a read-only user gets the not-available
 * panel and no request is sent; a `403` from the server leads to the
 * not-permitted state with the caches dropped. Searchable by the time
 * range and by every exact-match filter the backend declares, all of it
 * in the URL. The order is fixed, newest first. There is no automatic
 * refresh: the list changes on "Refresh" (or when its state changes), so
 * a `429` is never hidden behind a later poll - the rows already on
 * screen stay, marked as earlier results, under the "Try again in N s"
 * message.
 *
 * Rendering rules are those of `AuditLogTable`: untrusted text
 * everywhere, presence-only source, names-only fields.
 */
export function AuditLogPage() {
  return (
    <AdminOnlyPage area="the audit log">
      {(onDenied) => <AuditLogContent onDenied={onDenied} />}
    </AdminOnlyPage>
  );
}
