import { useLinkReferrers } from '../../hooks/useLinkAnalytics';
import { formatCount } from '../../model/analyticsOverview';
import type { ReferrerRow } from '../../model/linkAnalytics';
import { PaginatedTable, type TableColumn } from '../tables/PaginatedTable';
import { UntrustedText } from '../ui/UntrustedText';

const COLUMNS: readonly TableColumn<ReferrerRow>[] = [
  {
    id: 'referrer',
    header: 'Referring site',
    hideable: false,
    // Text only (T-160): a referrer is never turned into a link.
    cell: (row) =>
      row.referrer === '' ? (
        <span className="text-slate-500">Direct / none</span>
      ) : (
        <UntrustedText value={row.referrer} className="max-w-md" />
      ),
  },
  {
    id: 'count',
    header: 'Redirects (in range)',
    align: 'right',
    cell: (row) => formatCount(row.count),
  },
];

const NO_SORT: readonly never[] = [];

function getRowId(row: ReferrerRow): string {
  return row.referrer;
}

const COPY_ACTION = { label: 'Copy referrer', getValue: getRowId };

/** Props of {@link ReferrerTable}. */
export interface ReferrerTableProps {
  /** A valid slug. */
  slug: string;
}

/** Shown when the server computed the list from a capped sample. */
export const REFERRERS_TRUNCATED_NOTE =
  'This link has more traffic than is analysed for referrers: the list is ' +
  'based on the most recent 50,000 redirect events and at most 1,000 ' +
  'distinct referrers, so counts can be lower than the real totals.';

/** Says what a referrer is here: the site, not the page. */
export const REFERRERS_SITE_HINT =
  'Only the site a visitor came from is kept, never the page address. ' +
  'Visits from an app or without a referrer count as "Direct / none".';

/**
 * Referrers of one link for the global time range, most frequent first as
 * the server orders them (`GET .../{slug}/referrers`), server-paginated.
 *
 * A referrer is the referring SITE: the server reduces each one to its
 * origin (`scheme://host[:port]`, `http` / `https` only) before it groups,
 * so two pages of one site are one row, and it serves `""` - shown as
 * "Direct / none" - for no referrer and for one that is not an `http(s)`
 * URL. The console shows the value as served and reduces nothing itself.
 * A note says so when the answer is `truncated`. The values are still
 * attacker-controlled: rendered as text, copy copies the raw value.
 */
export function ReferrerTable({ slug }: ReferrerTableProps) {
  const { pagination, query } = useLinkReferrers(slug);
  return (
    <>
      <p className="text-sm text-slate-600">{REFERRERS_SITE_HINT}</p>
      {query.data?.truncated === true && (
        <p
          role="note"
          className="rounded-md border border-amber-300 bg-amber-50 px-3 py-2 text-sm text-amber-950"
        >
          {REFERRERS_TRUNCATED_NOTE}
        </p>
      )}
      <PaginatedTable
        label="Referrers"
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
        copyAction={COPY_ACTION}
        emptyTitle="No referrers in this range"
        emptyDescription="Referring sites appear here as the short link is followed from other websites."
      />
    </>
  );
}
