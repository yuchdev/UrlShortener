import type { ReactNode } from 'react';

import { describeApiError } from '../../api/queryApi';
import { PermissionGate } from '../../auth/PermissionGate';
import { ExportButton } from '../admin/ExportButton';
import { useAnalyticsOverview } from '../../hooks/useAnalyticsOverview';
import type { DateRangeState, TimezoneMode } from '../../model/analytics';
import {
  describeOverviewRange,
  fillSeries,
  formatShare,
  isTrackingCollected,
  TRACKING_TOTAL_KEYS,
  type AnalyticsOverview,
  type OverviewTotals,
  type SeriesPoint,
} from '../../model/analyticsOverview';
import { TimeSeriesChart } from '../charts/TimeSeriesChart';
import { TopListCard } from '../charts/TopListCard';
import { TIME_RANGE_OPTIONS } from '../layout/TopBar';
import { Button } from '../ui/Button';
import { EmptyState } from '../ui/EmptyState';
import { ErrorState } from '../ui/ErrorState';
import { Spinner } from '../ui/Spinner';
import { DateRangePicker } from './DateRangePicker';
import { MetricCard, MetricCardSkeleton } from './MetricCard';
import { StatusBadge } from './StatusBadge';

const ANALYTICS_EXPORT = ['analytics'] as const;

/** What a page body gets once a result is on screen. */
export interface OverviewView {
  /** The result being shown. */
  overview: AnalyticsOverview;
  /** Redirect series, completed with zero buckets. */
  redirects: SeriesPoint[];
  /** Suspicious-event series, completed with zero buckets. */
  suspicious: SeriesPoint[];
  /**
   * Whether the tracking-fed numbers are measurements; when `false` they
   * are shown as "not collected yet" (see `isTrackingCollected`).
   */
  trackingCollected: boolean;
  /** The result is an earlier one (stale or being replaced): dim it. */
  dimmed: boolean;
  /** Display timezone mode. */
  timezone: TimezoneMode;
}

/** Describes the selection in the operator's words. */
function describeSelection(dateRange: DateRangeState): string {
  const range =
    dateRange.kind === 'preset'
      ? (TIME_RANGE_OPTIONS.find((option) => option.value === dateRange.preset)
          ?.label ?? dateRange.preset)
      : `${dateRange.from} to ${dateRange.to}`;
  return `${range}, by ${dateRange.bucket}`;
}

function OverviewSkeleton() {
  return (
    <div
      role="status"
      aria-label="Loading analytics"
      className="flex flex-col gap-4"
    >
      <div className="grid grid-cols-2 gap-3 md:grid-cols-3 xl:grid-cols-5">
        {Array.from({ length: 10 }, (_, index) => (
          <MetricCardSkeleton key={index} />
        ))}
      </div>
      <div className="grid gap-4 xl:grid-cols-2">
        <div className="h-72 animate-pulse rounded-lg bg-slate-200 motion-reduce:animate-none" />
        <div className="h-72 animate-pulse rounded-lg bg-slate-200 motion-reduce:animate-none" />
      </div>
    </div>
  );
}

/** Props of {@link AnalyticsOverviewFrame}. */
export interface AnalyticsOverviewFrameProps {
  /** Page heading. */
  title: string;
  /** Renders the page body for a result. */
  children: (view: OverviewView) => ReactNode;
}

/**
 * Shared shell of the pages backed by `analytics.overview`: heading, the
 * date-range editor, and every non-happy state.
 *
 *  - without `analytics:read` nothing is requested and a notice is shown;
 *  - first load: a skeleton;
 *  - failure without a result: the error with its request id and, when a
 *    retry can help, "Try again";
 *  - failure with an earlier result (e.g. `429`): that result stays, dimmed
 *    and labelled "Earlier data" together with the range **it** covers and
 *    the range that was asked for; nothing is retried automatically;
 *  - a result is always captioned with the range the server applied.
 */
export function AnalyticsOverviewFrame({
  title,
  children,
}: AnalyticsOverviewFrameProps) {
  return (
    <div className="flex flex-col gap-4">
      <h1 className="text-xl font-semibold text-slate-900">{title}</h1>
      <PermissionGate
        permission="analytics:read"
        fallback={
          <EmptyState
            title="Not available"
            description="Your role does not include analytics."
          />
        }
      >
        <OverviewBody>{children}</OverviewBody>
      </PermissionGate>
    </div>
  );
}

function OverviewBody({
  children,
}: Pick<AnalyticsOverviewFrameProps, 'children'>) {
  const { dateRange, data, error, stale, updating, loading, isFetching, retry } =
    useAnalyticsOverview();
  const described = error === null ? null : describeApiError(error);
  const timezone = dateRange.timezone;

  return (
    <>
      <div className="flex flex-wrap items-end justify-between gap-3">
        <DateRangePicker showTimezone={false} />
        <ExportButton kinds={ANALYTICS_EXPORT} label="Export analytics…" />
      </div>

      {loading && <OverviewSkeleton />}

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
            The numbers below cover{' '}
            <strong>{describeOverviewRange(data.range, timezone)}</strong>, not
            necessarily the selected range ({describeSelection(dateRange)}).
          </p>
          {described.requestId !== undefined && (
            <p className="text-xs">
              Request ID: <code className="font-mono">{described.requestId}</code>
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
          <p
            data-testid="overview-range"
            className="flex flex-wrap items-center gap-2 text-sm text-slate-700"
          >
            {stale && <StatusBadge tone="warning">Earlier data</StatusBadge>}
            <span>
              Data for{' '}
              <span className="font-medium text-slate-900">
                {describeOverviewRange(data.range, timezone)}
              </span>
            </span>
            {updating && <Spinner label="Updating analytics" />}
          </p>
          {children({
            overview: data,
            redirects: fillSeries(data.series.redirects, data.range),
            suspicious: fillSeries(data.series.suspicious, data.range),
            trackingCollected: isTrackingCollected(data),
            dimmed: stale || updating,
            timezone,
          })}
        </>
      )}
    </>
  );
}

/** A metric the overview pages can show. */
export type OverviewMetricKey = keyof OverviewTotals;

const METRIC_LABELS: Readonly<Record<OverviewMetricKey, string>> = {
  redirects: 'Total redirects',
  successful_redirects: 'Successful redirects',
  failed_redirects: 'Failed redirects',
  active_url_pairs: 'Active URL pairs',
  unique_visitor_profiles: 'Unique visitor profiles',
  unique_fingerprints: 'Unique fingerprints',
  unique_ips: 'Unique IPs',
  suspicious_events: 'Suspicious events',
  bot_events: 'Bot-like events',
  tampering_events: 'Tampering events',
  fingerprint_regeneration_attempts: 'Fingerprint regeneration attempts',
};

const TRACKING_METRICS: ReadonlySet<OverviewMetricKey> = new Set(
  TRACKING_TOTAL_KEYS,
);

function metricDetail(
  key: OverviewMetricKey,
  totals: OverviewTotals,
): string | undefined {
  switch (key) {
    case 'successful_redirects':
    case 'failed_redirects':
      return totals.redirects === 0
        ? undefined
        : `${formatShare(totals[key], totals.redirects)} of redirects`;
    case 'active_url_pairs':
      return 'Right now, whatever the range';
    default:
      return undefined;
  }
}

/** Props of {@link OverviewMetrics}. */
export interface OverviewMetricsProps {
  /** Accessible name of the group, e.g. `Key metrics`. */
  label: string;
  /** The metrics to show, in order. */
  metrics: readonly OverviewMetricKey[];
  /** The result being shown. */
  view: OverviewView;
}

/**
 * A responsive grid of metric cards bound to `analytics.overview` totals.
 * Tracking-fed metrics show "Not collected yet" while
 * `view.trackingCollected` is `false`.
 */
export function OverviewMetrics({ label, metrics, view }: OverviewMetricsProps) {
  const totals = view.overview.totals;
  return (
    <div
      role="group"
      aria-label={label}
      className="grid grid-cols-2 gap-3 md:grid-cols-3 xl:grid-cols-5"
    >
      {metrics.map((key) => (
        <MetricCard
          key={key}
          label={METRIC_LABELS[key]}
          value={totals[key]}
          notCollected={!view.trackingCollected && TRACKING_METRICS.has(key)}
          detail={metricDetail(key, totals)}
          dimmed={view.dimmed}
        />
      ))}
    </div>
  );
}

const NOT_COLLECTED = (
  <EmptyState
    title="Not collected yet"
    description="No tracking data was recorded for this range, so there is nothing to chart. This is not a measured zero."
  />
);

/** Props of the overview chart panels. */
export interface OverviewPanelProps {
  /** The result being shown. */
  view: OverviewView;
}

/** "Redirects over time" (`series.redirects`). */
export function RedirectsOverTime({ view }: OverviewPanelProps) {
  return (
    <TimeSeriesChart
      title="Redirects over time"
      series={[{ label: 'Redirects', points: view.redirects }]}
      bucket={view.overview.range.bucket}
      timezone={view.timezone}
      emptyTitle="No redirects in this range"
      emptyDescription="Redirects appear here as short links are used."
      dimmed={view.dimmed}
    />
  );
}

/** "Suspicious events over time" (`series.suspicious`). */
export function SuspiciousOverTime({ view }: OverviewPanelProps) {
  return (
    <TimeSeriesChart
      title="Suspicious events over time"
      series={[{ label: 'Suspicious events', points: view.suspicious }]}
      bucket={view.overview.range.bucket}
      timezone={view.timezone}
      emptyTitle="No suspicious events in this range"
      unavailable={view.trackingCollected ? undefined : NOT_COLLECTED}
      dimmed={view.dimmed}
    />
  );
}

const RANKING_UNAVAILABLE = (
  <EmptyState
    title="Not available yet"
    description="Rankings are not part of the overview data yet; they arrive with per-link analytics."
  />
);

/**
 * "Top URL pairs" and "Top referrers". `analytics.overview` carries no
 * ranking, so both render their unavailable state until a later task feeds
 * them.
 */
export function TopLists() {
  return (
    <div className="grid gap-4 xl:grid-cols-2">
      <TopListCard
        title="Top URL pairs"
        labelHeader="Short code"
        valueHeader="Redirects"
        items={[]}
        unavailable={RANKING_UNAVAILABLE}
      />
      <TopListCard
        title="Top referrers"
        labelHeader="Referrer"
        valueHeader="Redirects"
        items={[]}
        unavailable={RANKING_UNAVAILABLE}
      />
    </div>
  );
}
