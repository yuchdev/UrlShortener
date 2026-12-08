import {
  AnalyticsOverviewFrame,
  OverviewMetrics,
  RedirectsOverTime,
  SuspiciousOverTime,
  TopLists,
  type OverviewMetricKey,
} from '../components/analytics/AnalyticsOverviewFrame';

const DASHBOARD_METRICS: readonly OverviewMetricKey[] = [
  'redirects',
  'successful_redirects',
  'failed_redirects',
  'unique_visitor_profiles',
  'unique_fingerprints',
  'unique_ips',
  'active_url_pairs',
  'suspicious_events',
  'bot_events',
  'fingerprint_regeneration_attempts',
];

/**
 * Dashboard (`/admin/dashboard`, the post-login landing page): the ten
 * headline metrics, redirects and suspicious events over time, and the top
 * lists, all for the global time range. Read-only and admin roles see the
 * same page; it has no actions.
 */
export function DashboardPage() {
  return (
    <AnalyticsOverviewFrame title="Dashboard">
      {(view) => (
        <>
          <OverviewMetrics
            label="Key metrics"
            metrics={DASHBOARD_METRICS}
            view={view}
          />
          <div className="grid gap-4 xl:grid-cols-2">
            <RedirectsOverTime view={view} />
            <SuspiciousOverTime view={view} />
          </div>
          <TopLists />
        </>
      )}
    </AnalyticsOverviewFrame>
  );
}
