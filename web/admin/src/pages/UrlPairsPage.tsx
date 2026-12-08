import { Link } from '@tanstack/react-router';

import { PermissionGate } from '../auth/PermissionGate';
import { ExportButton } from '../components/admin/ExportButton';
import { GlobalFilterBar } from '../components/analytics/GlobalFilterBar';
import {
  LinkEnabledButton,
  LinkEnabledFeedback,
  useLinkEnabledController,
} from '../components/analytics/LinkEnabledControl';
import { OpenShortLink } from '../components/analytics/UrlPairSummaryCard';
import {
  PaginatedTable,
  type TableColumn,
} from '../components/tables/PaginatedTable';
import { UntrustedText } from '../components/ui/UntrustedText';
import { useDateRange } from '../hooks/useDateRange';
import { useUrlPairs } from '../hooks/useUrlPairs';
import {
  isValidSlug,
  URL_PAIR_PAGINATION,
  type UrlPair,
  type UrlPairFilterField,
} from '../model/urlPairs';

// The toolbar hosts `q`; the bar hosts the rest. `status` omitted means the
// command default (active links); which other values are offered depends
// on the role (`useLinkListFilters`).
const BAR_FIELDS: readonly UrlPairFilterField[] = ['status', 'tag', 'campaign'];

const URL_PAIRS_EXPORT = ['url-pairs'] as const;

const STATUS_CLASS: Readonly<Record<string, string>> = {
  active: 'bg-emerald-100 text-emerald-900',
  disabled: 'bg-slate-200 text-slate-800',
  expired: 'bg-amber-100 text-amber-900',
  deleted: 'bg-red-100 text-red-900',
};

/** A server timestamp in the operator's display timezone. */
function Timestamp({ value }: { value: string | null }) {
  const { format } = useDateRange();
  if (value === null) {
    return <span className="text-slate-500">Never</span>;
  }
  const millis = Date.parse(value);
  // An unparsable value is shown exactly as the server sent it.
  const text = Number.isNaN(millis) ? value : format(Math.floor(millis / 1000));
  return (
    <time dateTime={value} className="whitespace-nowrap">
      {text}
    </time>
  );
}

const ROW_LINK_CLASS =
  'rounded text-sky-800 underline focus-visible:outline-2 ' +
  'focus-visible:outline-offset-2 focus-visible:outline-sky-600';

const COLUMNS: readonly TableColumn<UrlPair>[] = [
  {
    id: 'slug',
    header: 'Short code',
    hideable: false,
    truncate: true,
    title: (pair) => pair.slug,
    // The detail link is built from the slug only, into the console's own
    // route, and only when the slug matches the grammar.
    cell: (pair) =>
      isValidSlug(pair.slug) ? (
        <Link
          to="/url-pairs/$slug"
          params={{ slug: pair.slug }}
          className={`font-mono ${ROW_LINK_CLASS}`}
        >
          {pair.slug}
        </Link>
      ) : (
        <span className="font-mono">{pair.slug}</span>
      ),
  },
  {
    id: 'url',
    header: 'Target URL',
    // Plain text on purpose: the target is untrusted and is not a link.
    cell: (pair) => <UntrustedText value={pair.url} />,
  },
  {
    id: 'status',
    header: 'Status',
    cell: (pair) => (
      <span
        className={`rounded-full px-2 py-0.5 text-xs font-semibold ${
          STATUS_CLASS[pair.status] ?? 'bg-slate-200 text-slate-800'
        }`}
      >
        {pair.status}
      </span>
    ),
  },
  {
    id: 'total_redirects',
    header: 'Redirects',
    align: 'right',
    cell: (pair) => pair.stats.total_redirects.toLocaleString('en-US'),
  },
  {
    id: 'last_accessed_at',
    header: 'Last redirect',
    cell: (pair) => <Timestamp value={pair.stats.last_accessed_at} />,
  },
  {
    id: 'created_at',
    header: 'Created',
    cell: (pair) => <Timestamp value={pair.created_at} />,
  },
  {
    id: 'updated_at',
    header: 'Updated',
    cell: (pair) => <Timestamp value={pair.updated_at} />,
  },
];

function getRowId(pair: UrlPair): string {
  return pair.slug;
}

const COPY_ACTION = {
  label: 'Copy short code',
  getValue: getRowId,
};

/**
 * URL pairs (`/admin/url-pairs`): the server-paginated list of links.
 *
 * The short code opens the link's detail page. Row actions: "Analytics"
 * (the same page under `/admin/analytics/links/{slug}`), "Open short
 * link" (only for an `http(s)` short URL the server returned; new tab,
 * `rel="noopener noreferrer"`), "Copy short code", and - for a user with
 * `url_pairs:write` - "Disable" behind a confirmation dialog that names
 * the slug, or "Enable". A row changes only after the server has
 * confirmed and the list has been refetched. There is no delete.
 */
export function UrlPairsPage() {
  const { pagination, filters, statusOptions, query } = useUrlPairs();
  const controller = useLinkEnabledController();
  const { data, error, isFetching, refetch } = query;
  const filtered = Object.keys(filters.filters).length > 0;

  return (
    <div className="flex flex-col gap-4">
      <div className="flex flex-wrap items-baseline gap-x-4 gap-y-1">
        <h1 className="text-xl font-semibold text-slate-900">URL Pairs</h1>
        <PermissionGate permission="analytics:read">
          <Link to="/analytics/links" className={`text-sm ${ROW_LINK_CLASS}`}>
            Link analytics
          </Link>
        </PermissionGate>
        <span className="ml-auto">
          <ExportButton
            kinds={URL_PAIRS_EXPORT}
            linkFilters={filters.filters}
            label="Export URL pairs…"
          />
        </span>
      </div>
      <LinkEnabledFeedback controller={controller} />
      <GlobalFilterBar
        fields={BAR_FIELDS}
        controls={filters}
        statusOptions={statusOptions}
        statusDefaultLabel="Active (default)"
      />
      <PaginatedTable
        label="URL pairs"
        columns={COLUMNS}
        data={data}
        error={error}
        isFetching={isFetching}
        onRetry={() => {
          void refetch();
        }}
        getRowId={getRowId}
        pagination={pagination}
        sortFields={URL_PAIR_PAGINATION.sortFields}
        search={{
          label: 'Search URL pairs',
          placeholder: 'Short code or target URL',
          value: filters.filters.q ?? '',
          onChange: (text) => {
            filters.setFilters({ q: text }, { replace: true });
          },
        }}
        copyAction={COPY_ACTION}
        rowActions={(pair) =>
          isValidSlug(pair.slug) ? (
            <span className="inline-flex items-center gap-1 align-middle">
              <Link
                to="/analytics/links/$slug"
                params={{ slug: pair.slug }}
                aria-label={`Analytics for ${pair.slug}`}
                className={`px-2.5 py-1.5 text-sm font-medium ${ROW_LINK_CLASS}`}
              >
                Analytics
              </Link>
              <OpenShortLink shortUrl={pair.short_url} slug={pair.slug} />
              <LinkEnabledButton
                controller={controller}
                slug={pair.slug}
                status={pair.status}
              />
            </span>
          ) : null
        }
        emptyTitle={filtered ? 'No matching URL pairs' : 'No URL pairs yet'}
        emptyDescription={
          filtered
            ? 'No URL pair matches the current filters.'
            : 'Short links appear here once they are created.'
        }
      />
    </div>
  );
}
