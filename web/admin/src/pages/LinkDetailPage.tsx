import { useQueryClient } from '@tanstack/react-query';
import { Link, useParams } from '@tanstack/react-router';
import {
  useCallback,
  useEffect,
  useRef,
  useState,
  type ReactNode,
} from 'react';

import type { ApiError } from '../api/apiClient';
import { linkAnalyticsScope } from '../api/linkAnalyticsApi';
import { describeApiError } from '../api/queryApi';
import { PermissionGate } from '../auth/PermissionGate';
import { useAuth } from '../auth/useAuth';
import {
  isAccessDenied,
  useReportDenied,
} from '../components/admin/AdminOnlyPage';
import { ExportButton } from '../components/admin/ExportButton';
import { DateRangePicker } from '../components/analytics/DateRangePicker';
import { LinkEditForm } from '../components/analytics/LinkEditForm';
import {
  LinkEnabledButton,
  LinkEnabledFeedback,
  useLinkEnabledController,
} from '../components/analytics/LinkEnabledControl';
import { MetricCard } from '../components/analytics/MetricCard';
import { RecentRedirectEventsTable } from '../components/analytics/RecentRedirectEventsTable';
import { ReferrerTable } from '../components/analytics/ReferrerTable';
import { RiskBadge } from '../components/analytics/RiskBadge';
import { ServerTimestamp } from '../components/analytics/ServerTimestamp';
import { StatusBadge } from '../components/analytics/StatusBadge';
import { UrlPairSummaryCard } from '../components/analytics/UrlPairSummaryCard';
import { TimeSeriesChart } from '../components/charts/TimeSeriesChart';
import {
  PaginatedTable,
  type TableColumn,
} from '../components/tables/PaginatedTable';
import { ActionError } from '../components/ui/ActionError';
import { Button } from '../components/ui/Button';
import { EmptyState } from '../components/ui/EmptyState';
import { ErrorState } from '../components/ui/ErrorState';
import { SurrogateId } from '../components/privacy/SurrogateId';
import { Spinner } from '../components/ui/Spinner';
import { useDateRange } from '../hooks/useDateRange';
import {
  useLinkSummary,
  useLinkTimeseries,
  useLinkVisitors,
  type KeptResult,
  type Ranged,
} from '../hooks/useLinkAnalytics';
import { useUrlPair } from '../hooks/useUrlPair';
import { formatTimestamp } from '../model/analytics';
import { fillSeries, formatCount } from '../model/analyticsOverview';
import { toDisplayText } from '../model/displayText';
import { formatPercent, type LinkVisitorRow } from '../model/linkAnalytics';
import { isValidSlug, type UrlPair } from '../model/urlPairs';

// Aggregate counts for both roles; the raw events only for an Admin.
const LINK_EXPORTS = ['analytics', 'redirect-events'] as const;

const BACK_LINK_CLASS =
  'rounded text-sm font-medium text-sky-800 underline ' +
  'focus-visible:outline-2 focus-visible:outline-offset-2 ' +
  'focus-visible:outline-sky-600';

interface SectionProps {
  title: string;
  /**
   * `false` when the content is a `PaginatedTable` of the same name, which
   * is a labelled region itself: the heading then stands alone.
   */
  region?: boolean;
  children: ReactNode;
}

function Section({ title, region = true, children }: SectionProps) {
  const heading = (
    <h2 className="text-lg font-semibold text-slate-900">{title}</h2>
  );
  return region ? (
    <section aria-label={title} className="flex flex-col gap-3">
      {heading}
      {children}
    </section>
  ) : (
    <div className="flex flex-col gap-3">
      {heading}
      {children}
    </div>
  );
}

const NOT_COLLECTED = (
  <EmptyState
    title="Not collected yet"
    description="Visitor tracking does not record data for this link yet, so there is nothing to list. This is not a measured zero."
  />
);

interface KeptPanelProps<T> {
  /** What is loading, e.g. `link summary`. */
  label: string;
  result: KeptResult<Ranged<T>>;
  children: (data: Ranged<T>, dimmed: boolean) => ReactNode;
}

/**
 * Every state of a range-bound read, as on the dashboard: spinner, error
 * with request id and retry, and - when an earlier result is kept - that
 * result dimmed and labelled with the range **it** covers.
 */
function KeptPanel<T>({ label, result, children }: KeptPanelProps<T>) {
  const { dateRange } = useDateRange();
  const { data, error, stale, updating, loading, isFetching, retry } = result;
  const described = error === null ? null : describeApiError(error);
  const covers =
    data === undefined
      ? ''
      : `${formatTimestamp(data.range.from, dateRange.timezone)} – ${formatTimestamp(data.range.to, dateRange.timezone)}`;
  return (
    <>
      {loading && <Spinner label={`Loading ${label}`} />}
      {described !== null && data === undefined && (
        <ErrorState
          title={described.title}
          message={described.message}
          requestId={described.requestId}
          onRetry={described.retryable ? retry : undefined}
        />
      )}
      {described !== null && data !== undefined && (
        <div
          role="alert"
          className="flex flex-col gap-1 rounded-lg border border-amber-300 bg-amber-50 px-4 py-3 text-sm text-amber-950"
        >
          <p className="font-semibold">
            {described.title}: showing earlier data
          </p>
          <p>{described.message}</p>
          <p>
            The {label} below covers <strong>{covers}</strong>, not necessarily
            the selected range.
          </p>
          {described.requestId !== undefined && (
            <p className="text-xs">
              Request ID:{' '}
              <code className="font-mono">{described.requestId}</code>
            </p>
          )}
          {described.retryable && (
            <div className="mt-1">
              <Button
                variant="secondary"
                size="sm"
                onClick={retry}
                disabled={isFetching}
              >
                Try again
              </Button>
            </div>
          )}
        </div>
      )}
      {data !== undefined && (
        <>
          <p className="flex flex-wrap items-center gap-2 text-sm text-slate-700">
            {stale && <StatusBadge tone="warning">Earlier data</StatusBadge>}
            <span>
              Data for{' '}
              <span className="font-medium text-slate-900">{covers}</span>
            </span>
            {updating && <Spinner label={`Updating ${label}`} />}
          </p>
          {children(data, stale || updating)}
        </>
      )}
    </>
  );
}

const VISITOR_COLUMNS: readonly TableColumn<LinkVisitorRow>[] = [
  {
    id: 'visitor_id',
    header: 'Visitor profile',
    hideable: false,
    // The surrogate id, linking to the profile's explorer page. Nothing
    // about the profile is requested until the link is followed.
    cell: (row) => <SurrogateId id={row.visitor_id} kind="visitor" />,
  },
  {
    id: 'first_seen_at',
    header: 'First seen',
    cell: (row) => <ServerTimestamp value={row.first_seen_at} />,
  },
  {
    id: 'last_seen_at',
    header: 'Last seen',
    cell: (row) => <ServerTimestamp value={row.last_seen_at} />,
  },
  {
    id: 'redirect_count',
    header: 'Redirects',
    align: 'right',
    cell: (row) => formatCount(row.redirect_count),
  },
  {
    id: 'risk_level',
    header: 'Risk',
    cell: (row) => <RiskBadge level={toDisplayText(row.risk_level)} />,
  },
];

const NO_SORT: readonly never[] = [];

function visitorRowId(row: LinkVisitorRow): string {
  return row.visitor_id;
}

/**
 * Shown instead of the visitor list to a session without admin access:
 * the list of individual visitors is a traversal of identity data, and
 * the aggregate count of the summary is all that role gets. A statement,
 * not an error.
 */
const VISITORS_ADMIN_ONLY = (
  <Section title="Visitor profiles">
    <p className="rounded-lg border border-slate-200 bg-white px-4 py-3 text-sm text-slate-700">
      The list of individual visitor profiles is available to administrators
      only. The number of unique visitors of this link is in the summary
      above.
    </p>
  </Section>
);

/**
 * Visitor profiles of the link, for an Admin session. The route states
 * itself whether tracking is collected (`tracking.available` beside
 * `items`): `false` is "Not collected yet", never an empty table that
 * would read as "no visitors". Each row names the visitor by its
 * surrogate id, linking to the profile's explorer page.
 *
 * When the server refuses the list although the hint said Admin (the
 * viewer was demoted elsewhere), the section falls back to the
 * administrators-only note, the cached list is dropped and the session is
 * re-read, which updates the role and with it this page.
 */
function AdminVisitorsSection({
  slug,
  onDenied,
}: {
  slug: string;
  onDenied: () => void;
}) {
  const { pagination, query } = useLinkVisitors(slug);
  useReportDenied(query.error, onDenied);
  if (isAccessDenied(query.error)) {
    return VISITORS_ADMIN_ONLY;
  }
  if (query.data?.tracking?.available === false) {
    return <Section title="Visitor profiles">{NOT_COLLECTED}</Section>;
  }
  return (
    <Section title="Visitor profiles" region={false}>
      <PaginatedTable
        label="Visitor profiles"
        columns={VISITOR_COLUMNS}
        data={query.data}
        error={query.error}
        isFetching={query.isFetching}
        onRetry={() => {
          void query.refetch();
        }}
        getRowId={visitorRowId}
        pagination={pagination}
        sortFields={NO_SORT}
        emptyTitle="No visitors recorded for this link"
      />
    </Section>
  );
}

/**
 * The visitor section of the page. An Admin session (the
 * `console_users:manage` hint) gets the list; any other session gets the
 * administrators-only note and **no visitors request is sent** - the list
 * component, and with it the query, is not mounted.
 */
function VisitorsSection({ slug }: { slug: string }) {
  const { hasPermission, refresh } = useAuth();
  const client = useQueryClient();
  const [refused, setRefused] = useState(false);
  const onDenied = useCallback(() => {
    setRefused(true);
  }, []);
  useEffect(() => {
    if (!refused) {
      return;
    }
    // Runs after the list has unmounted: nothing refetches what is
    // removed here.
    client.removeQueries({ queryKey: linkAnalyticsScope(slug, 'visitors') });
    void refresh();
  }, [refused, client, refresh, slug]);
  if (refused || !hasPermission('console_users:manage')) {
    return VISITORS_ADMIN_ONLY;
  }
  return <AdminVisitorsSection slug={slug} onDenied={onDenied} />;
}

/** The analytics half of the page; everything follows the global range. */
function LinkAnalyticsSections({ slug }: { slug: string }) {
  const { dateRange } = useDateRange();
  const summary = useLinkSummary(slug);
  const timeseries = useLinkTimeseries(slug);
  return (
    <>
      <DateRangePicker showTimezone={false} />
      <Section title="Summary">
        <KeptPanel label="link summary" result={summary}>
          {({ body }, dimmed) => {
            // The summary's own statement; never inferred from zeros.
            const collected = body.tracking.available;
            return (
              <>
                <div
                  role="group"
                  aria-label="Link metrics"
                  className="grid grid-cols-2 gap-3 md:grid-cols-3 xl:grid-cols-5"
                >
                  <MetricCard
                    label="Redirects in range"
                    value={body.redirects}
                    detail="Requests for this link in the range above, refused ones included"
                    dimmed={dimmed}
                  />
                  <MetricCard
                    label="Unique visitors"
                    value={body.unique_visitors}
                    notCollected={!collected}
                    dimmed={dimmed}
                  />
                  <MetricCard
                    label="Unique fingerprints"
                    value={body.unique_fingerprints}
                    notCollected={!collected}
                    dimmed={dimmed}
                  />
                  <MetricCard
                    label="Unique IPs"
                    value={body.unique_ips}
                    notCollected={!collected}
                    dimmed={dimmed}
                  />
                  <MetricCard
                    label="Suspicious share (%)"
                    value={Math.round(body.suspicious_pct)}
                    detail={`${formatPercent(body.suspicious_pct)} of tracked events`}
                    notCollected={!collected}
                    dimmed={dimmed}
                  />
                </div>
                <p className="text-sm text-slate-700">
                  Last redirect (all time, whatever the range):{' '}
                  <ServerTimestamp value={body.last_redirect} />
                </p>
              </>
            );
          }}
        </KeptPanel>
      </Section>
      <Section title="Redirect timeline">
        <KeptPanel label="redirect timeline" result={timeseries}>
          {({ body, range }, dimmed) => (
            <TimeSeriesChart
              title="Redirects over time"
              series={[{ label: 'Redirects', points: fillSeries(body, range) }]}
              bucket={range.bucket}
              timezone={dateRange.timezone}
              emptyTitle="No redirects in this range"
              emptyDescription="Redirects appear here as the short link is used."
              dimmed={dimmed}
            />
          )}
        </KeptPanel>
      </Section>
      <Section title="Referrers" region={false}>
        <ReferrerTable slug={slug} />
      </Section>
      <VisitorsSection slug={slug} />
      <Section title="Recent redirect events" region={false}>
        <RecentRedirectEventsTable slug={slug} />
      </Section>
    </>
  );
}

interface EditState {
  pair: UrlPair;
  changed: boolean;
}

function LinkDetail({ slug }: { slug: string }) {
  const query = useUrlPair(slug);
  const controller = useLinkEnabledController();
  const [edit, setEdit] = useState<EditState | null>(null);
  const [opening, setOpening] = useState(false);
  const [openError, setOpenError] = useState<ApiError | null>(null);
  const [saved, setSaved] = useState('');
  const [deleted, setDeleted] = useState<ApiError | null>(null);
  const editButton = useRef<HTMLButtonElement>(null);
  const { data: pair, error, refetch } = query;

  // T-166: the link is read again before the form opens; the form shows
  // that fresh state, never the one that happened to be on screen.
  const openEdit = (shown: UrlPair) => {
    if (opening) {
      return;
    }
    setOpening(true);
    setOpenError(null);
    setSaved('');
    setDeleted(null);
    void refetch().then((fresh) => {
      setOpening(false);
      if (fresh.error !== null || fresh.data === undefined) {
        setOpenError(fresh.error);
        return;
      }
      if (fresh.data.status === 'deleted') {
        // Deleted since the page loaded: the card now says so and offers
        // no controls; there is nothing to edit.
        return;
      }
      setEdit({
        pair: fresh.data,
        changed: fresh.data.updated_at !== shown.updated_at,
      });
    });
  };

  if (pair === undefined) {
    if (error === null) {
      return <Spinner label="Loading link" />;
    }
    if (error.code === 'not_found') {
      return (
        <EmptyState
          title="Link not found"
          description={`No link has the short code ${slug}. It may have been deleted.`}
        />
      );
    }
    const described = describeApiError(error);
    return (
      <ErrorState
        title={described.title}
        message={described.message}
        requestId={described.requestId}
        onRetry={
          described.retryable
            ? () => {
                void refetch();
              }
            : undefined
        }
      />
    );
  }

  return (
    <>
      <LinkEnabledFeedback controller={controller} />
      <p
        role="status"
        aria-live="polite"
        className={
          saved === ''
            ? 'sr-only'
            : 'rounded-lg border border-emerald-200 bg-emerald-50 px-4 py-2 text-sm text-emerald-900'
        }
      >
        {saved}
      </p>
      {openError !== null && (
        <ActionError
          summary={`Opening the edit form for ${slug} failed`}
          error={openError}
          onRetry={() => {
            openEdit(pair);
          }}
          retrying={opening}
        />
      )}
      {deleted !== null && (
        <ActionError summary={`Saving link ${slug} failed`} error={deleted} />
      )}
      <UrlPairSummaryCard
        pair={pair}
        actions={
          <PermissionGate permission="url_pairs:write">
            <div className="flex flex-wrap items-center gap-2">
              {pair.status !== 'deleted' && edit === null && (
                <Button
                  ref={editButton}
                  variant="secondary"
                  size="sm"
                  aria-disabled={opening}
                  onClick={() => {
                    openEdit(pair);
                  }}
                >
                  {opening ? 'Loading current values…' : 'Edit'}
                </Button>
              )}
              <LinkEnabledButton
                controller={controller}
                slug={pair.slug}
                status={pair.status}
              />
            </div>
          </PermissionGate>
        }
      />
      {edit !== null && pair.status !== 'deleted' && (
        <PermissionGate permission="url_pairs:write">
          <LinkEditForm
            key={edit.pair.updated_at}
            pair={edit.pair}
            changedSinceShown={edit.changed}
            onClose={() => {
              setEdit(null);
            }}
            onSaved={() => {
              setEdit(null);
              setSaved(`Changes to link ${slug} saved.`);
            }}
            onDeleted={(error) => {
              // The mutation has already refetched the link: the card
              // shows it as deleted, without Edit or Enable / Disable.
              setEdit(null);
              setDeleted(error);
            }}
          />
        </PermissionGate>
      )}
      <PermissionGate
        permission="analytics:read"
        fallback={
          <EmptyState
            title="Analytics not available"
            description="Your role does not include analytics."
          />
        }
      >
        <LinkAnalyticsSections slug={slug} />
      </PermissionGate>
    </>
  );
}

/**
 * Detail of one link, deep-linkable as `/admin/url-pairs/{slug}` and
 * `/admin/analytics/links/{slug}`: identity (read-only), the admin-only
 * edit / enable / disable actions, and the link's analytics for the global
 * time range (summary, timeline, referrers, visitors, recent events), all
 * of it URL state.
 *
 * A slug that does not match the slug grammar is reported as an invalid
 * link **without** asking the server; an unknown one is the not-found
 * state (`404`). A read-only user gets the whole page minus the mutation
 * controls, and so does anyone looking at a deleted link: the server
 * refuses every change to it (`409 slug_conflict`). When that refusal
 * arrives anyway - the link was deleted elsewhere while the page was open -
 * the page says "This link was deleted; it cannot be edited here." and
 * shows the link as it now is.
 */
export function LinkDetailPage() {
  const params = useParams({ strict: false });
  const slug = typeof params.slug === 'string' ? params.slug : '';
  const valid = isValidSlug(slug);
  return (
    <div className="flex flex-col gap-4">
      <div className="flex flex-wrap items-baseline gap-x-4 gap-y-1">
        <h1 className="text-xl font-semibold text-slate-900">
          {valid ? (
            <>
              Link <span className="font-mono">{slug}</span>
            </>
          ) : (
            'Invalid link'
          )}
        </h1>
        <Link to="/url-pairs" className={BACK_LINK_CLASS}>
          All URL pairs
        </Link>
        <Link to="/analytics/links" className={BACK_LINK_CLASS}>
          Link analytics
        </Link>
        {valid && (
          <span className="ml-auto">
            <ExportButton
              kinds={LINK_EXPORTS}
              slug={slug}
              label="Export this link…"
            />
          </span>
        )}
      </div>
      {valid ? (
        <LinkDetail key={slug} slug={slug} />
      ) : (
        <EmptyState
          title="This is not a valid link address"
          description="A short code is 3 to 64 letters, digits, hyphens or underscores and starts with a letter or digit. Check the address, or pick the link from the list."
        />
      )}
    </div>
  );
}
