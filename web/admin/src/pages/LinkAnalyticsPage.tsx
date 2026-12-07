import { Link } from '@tanstack/react-router';
import type { ReactNode } from 'react';

import { PermissionGate } from '../auth/PermissionGate';
import { DateRangePicker } from '../components/analytics/DateRangePicker';
import { GlobalFilterBar } from '../components/analytics/GlobalFilterBar';
import { ServerTimestamp } from '../components/analytics/ServerTimestamp';
import { StatusBadge } from '../components/analytics/StatusBadge';
import { LinkStatusBadge } from '../components/analytics/UrlPairSummaryCard';
import {
  PaginatedTable,
  type TableColumn,
} from '../components/tables/PaginatedTable';
import { EmptyState } from '../components/ui/EmptyState';
import { UntrustedText } from '../components/ui/UntrustedText';
import { useLinkAnalyticsList } from '../hooks/useLinkAnalytics';
import { formatCount } from '../model/analyticsOverview';
import {
  formatPercent,
  LINK_ANALYTICS_PAGINATION,
  type LinkAnalyticsRow,
} from '../model/linkAnalytics';
import { isValidSlug, type UrlPairFilterField } from '../model/urlPairs';

const BAR_FIELDS: readonly UrlPairFilterField[] = ['status', 'tag', 'campaign'];

const SLUG_LINK_CLASS =
  'rounded font-mono text-sky-800 underline focus-visible:outline-2 ' +
  'focus-visible:outline-offset-2 focus-visible:outline-sky-600';

/**
 * Column headers. "All time" figures count since the link was created and
 * ignore the date range; "in range" figures cover the selected range. The
 * link's detail page shows the redirects *of the range*, so the two must
 * never read as the same number.
 */
export const LINK_ANALYTICS_HEADERS = {
  redirects: 'Redirects (all time)',
  lastRedirect: 'Last redirect (all time)',
  uniqueVisitors: 'Unique visitors (in range)',
  uniqueIps: 'Unique IPs (in range)',
  uniqueFingerprints: 'Unique fingerprints (in range)',
  suspicious: 'Suspicious % (in range)',
} as const;

/**
 * The columns for one answer.
 *
 * @param collected The list's `tracking.available`: `false` renders every
 *   tracking-fed cell as "Not collected yet" - never a zero nobody
 *   measured.
 * @returns The column definitions.
 */
function buildColumns(
  collected: boolean,
): readonly TableColumn<LinkAnalyticsRow>[] {
  const tracked = (value: string): ReactNode =>
    collected ? value : <StatusBadge>Not collected yet</StatusBadge>;
  return [
    {
      id: 'slug',
      header: 'Short code',
      hideable: false,
      cell: (row) =>
        // The slug is the only value ever used in a link, and only into the
        // console's own route, after the grammar check.
        isValidSlug(row.slug) ? (
          <Link
            to="/analytics/links/$slug"
            params={{ slug: row.slug }}
            className={SLUG_LINK_CLASS}
          >
            {row.slug}
          </Link>
        ) : (
          <UntrustedText value={row.slug} className="font-mono" />
        ),
    },
    {
      id: 'url',
      header: 'Target URL',
      // Plain text on purpose: the target is untrusted and is not a link.
      cell: (row) => <UntrustedText value={row.url} />,
    },
    {
      id: 'created_at',
      header: 'Created',
      cell: (row) => <ServerTimestamp value={row.created_at} />,
    },
    {
      id: 'redirects',
      header: LINK_ANALYTICS_HEADERS.redirects,
      align: 'right',
      cell: (row) => formatCount(row.redirects),
    },
    {
      id: 'unique_visitors',
      header: LINK_ANALYTICS_HEADERS.uniqueVisitors,
      align: 'right',
      cell: (row) => tracked(formatCount(row.unique_visitors)),
    },
    {
      id: 'unique_ips',
      header: LINK_ANALYTICS_HEADERS.uniqueIps,
      align: 'right',
      cell: (row) => tracked(formatCount(row.unique_ips)),
    },
    {
      id: 'unique_fingerprints',
      header: LINK_ANALYTICS_HEADERS.uniqueFingerprints,
      align: 'right',
      cell: (row) => tracked(formatCount(row.unique_fingerprints)),
    },
    {
      id: 'last_redirect',
      header: LINK_ANALYTICS_HEADERS.lastRedirect,
      cell: (row) => <ServerTimestamp value={row.last_redirect} />,
    },
    {
      id: 'suspicious_pct',
      header: LINK_ANALYTICS_HEADERS.suspicious,
      align: 'right',
      cell: (row) => tracked(formatPercent(row.suspicious_pct)),
    },
    {
      id: 'status',
      header: 'Status',
      cell: (row) => <LinkStatusBadge status={row.status} />,
    },
  ];
}

const COLUMNS_COLLECTED = buildColumns(true);
const COLUMNS_NOT_COLLECTED = buildColumns(false);

function getRowId(row: LinkAnalyticsRow): string {
  return row.slug;
}

const COPY_ACTION = { label: 'Copy short code', getValue: getRowId };

function LinkAnalyticsList() {
  const { pagination, filters, statusOptions, query } =
    useLinkAnalyticsList();
  const filtered = Object.keys(filters.filters).length > 0;
  return (
    <>
      <DateRangePicker showTimezone={false} showBucket={false} />
      <p className="text-sm text-slate-700">
        The date range applies to the “in range” columns only (visitors, IPs,
        fingerprints, suspicious share). “All time” columns count every redirect
        since the link was created and do not change with the range; a link’s
        own page shows its redirects for the range.
      </p>
      <GlobalFilterBar
        fields={BAR_FIELDS}
        controls={filters}
        statusOptions={statusOptions}
        statusDefaultLabel="Active (default)"
      />
      <PaginatedTable
        label="Link analytics"
        // The flag is stated once for the whole answer, beside `items`.
        columns={
          query.data?.tracking?.available === true
            ? COLUMNS_COLLECTED
            : COLUMNS_NOT_COLLECTED
        }
        data={query.data}
        error={query.error}
        isFetching={query.isFetching}
        onRetry={() => {
          void query.refetch();
        }}
        getRowId={getRowId}
        pagination={pagination}
        sortFields={LINK_ANALYTICS_PAGINATION.sortFields}
        search={{
          label: 'Search links',
          placeholder: 'Short code or target URL',
          value: filters.filters.q ?? '',
          onChange: (text) => {
            filters.setFilters({ q: text }, { replace: true });
          },
        }}
        copyAction={COPY_ACTION}
        emptyTitle={filtered ? 'No matching links' : 'No links yet'}
        emptyDescription={
          filtered
            ? 'No link matches the current filters.'
            : 'Links appear here once they are created.'
        }
      />
    </>
  );
}

/**
 * Link analytics (`/admin/analytics/links`): one row per link with its
 * redirect and visitor figures (`analytics.links`), server-paginated,
 * sortable and filterable like the URL-pair list (including its role
 * rule: `all` / `deleted` links only with `url_pairs:write`, and such a
 * `status` in the address is dropped for a read-only user). The short code opens
 * the link's detail page. Redirects and last redirect are lifetime
 * figures and labelled so; the tracking-fed figures cover the date range
 * and read "Not collected yet" while the answer's `tracking.available` is
 * `false`.
 */
export function LinkAnalyticsPage() {
  return (
    <div className="flex flex-col gap-4">
      <h1 className="text-xl font-semibold text-slate-900">Link Analytics</h1>
      <PermissionGate
        permission="analytics:read"
        fallback={
          <EmptyState
            title="Not available"
            description="Your role does not include analytics."
          />
        }
      >
        <LinkAnalyticsList />
      </PermissionGate>
    </div>
  );
}
