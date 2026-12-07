import { PrivacyNotice } from '../privacy/PrivacyNotice';
import { useState } from 'react';

import type { IdentityListConfig } from '../../api/identityApi';
import { useIdentityList } from '../../hooks/useIdentityExplorer';
import { isAccessDenied, useReportDenied } from '../admin/AdminOnlyPage';
import { PaginatedTable, type TableColumn } from '../tables/PaginatedTable';
import { Button } from '../ui/Button';
import { IdentityFilterBar } from './IdentityFilterBar';

/** Props of {@link IdentityListView}. */
export interface IdentityListViewProps<
  TItem extends { id: string },
  TSort extends string,
> {
  /** Page heading, e.g. `Visitor Profiles`. */
  title: string;
  /** Accessible name of the table, e.g. `Visitor profiles`. */
  tableLabel: string;
  /** Plural, lower-case name of the rows, e.g. `visitor profiles`. */
  plural: string;
  /** One sentence under the heading. */
  intro: string;
  /** The list. */
  config: IdentityListConfig<TItem, TSort>;
  /** Columns; a column is sortable when its id is a sort field. */
  columns: readonly TableColumn<TItem>[];
  /** Reports a `403 not_authorized`; see `AdminOnlyPage`. */
  onDenied: () => void;
}

/**
 * Body of the three identity list pages: heading, the enumerated filters,
 * and the server-paginated, server-sorted table.
 *
 * The list is read when the page opens, when its URL state changes and on
 * "Refresh" - never in the background. An empty answer does not say why it
 * is empty (the routes carry no "tracking available" flag), so the empty
 * state names both possibilities - nothing collected yet, or nothing
 * matching - without claiming either. A `429` keeps the rows on screen
 * under "Try again in N s"; a `403` is reported to the page gate.
 */
export function IdentityListView<
  TItem extends { id: string },
  TSort extends string,
>({
  title,
  tableLabel,
  plural,
  intro,
  config,
  columns,
  onDenied,
}: IdentityListViewProps<TItem, TSort>) {
  const { pagination, filters, query } = useIdentityList(config);
  const { data, error, isFetching, refetch } = query;
  const [announcement, setAnnouncement] = useState('');
  const filtered = filters.fields.some(
    (field) => filters.filters[field] !== undefined,
  );

  useReportDenied(error, onDenied);

  const refresh = () => {
    if (isFetching) {
      return;
    }
    setAnnouncement('');
    void refetch().then((result) => {
      setAnnouncement(
        result.error === null
          ? `${tableLabel} refreshed.`
          : `Refreshing ${plural} failed.`,
      );
    });
  };

  return (
    <div className="flex flex-col gap-4">
      <div className="flex flex-col gap-1">
        <h1 className="text-xl font-semibold text-slate-900">{title}</h1>
        <p className="text-sm text-slate-600">
          {intro} Administrators only; every read of identity data is recorded
          in the audit log and rate limited.
        </p>
      </div>
      <PrivacyNotice />
      <IdentityFilterBar label={`${tableLabel} filters`} controls={filters} />
      <p className="sr-only" role="status" aria-live="polite">
        {announcement}
      </p>
      <PaginatedTable
        label={tableLabel}
        columns={columns}
        data={data}
        error={isAccessDenied(error) ? null : error}
        isFetching={isFetching}
        onRetry={() => {
          void refetch();
        }}
        getRowId={(row) => row.id}
        pagination={pagination}
        sortFields={config.pagination.sortFields}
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
        emptyTitle={
          filtered ? `No matching ${plural}` : `No ${plural} to show`
        }
        emptyDescription={
          filtered
            ? 'Nothing matches the selected filters - or no identity data has been collected yet.'
            : 'No identity data has been collected yet, or none is retained any more. Records appear here once visitor tracking writes them.'
        }
        emptyAction={
          filtered ? (
            <Button variant="secondary" onClick={filters.clearFilters}>
              Clear filters
            </Button>
          ) : undefined
        }
      />
    </div>
  );
}
