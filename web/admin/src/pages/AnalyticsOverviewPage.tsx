import type { ReactNode } from 'react';

import {
  AnalyticsOverviewFrame,
  OverviewMetrics,
  RedirectsOverTime,
  SuspiciousOverTime,
  TopLists,
  type OverviewMetricKey,
} from '../components/analytics/AnalyticsOverviewFrame';
import { Card } from '../components/ui/Card';
import { EmptyState } from '../components/ui/EmptyState';

const TRAFFIC_METRICS: readonly OverviewMetricKey[] = [
  'redirects',
  'successful_redirects',
  'failed_redirects',
  'active_url_pairs',
];

const IDENTITY_METRICS: readonly OverviewMetricKey[] = [
  'unique_visitor_profiles',
  'unique_fingerprints',
  'unique_ips',
];

const SECURITY_METRICS: readonly OverviewMetricKey[] = [
  'suspicious_events',
  'bot_events',
  'tampering_events',
  'fingerprint_regeneration_attempts',
];

function Section({ title, children }: { title: string; children: ReactNode }) {
  return (
    <section aria-label={title} className="flex flex-col gap-3">
      <h2 className="text-lg font-semibold text-slate-900">{title}</h2>
      {children}
    </section>
  );
}

/**
 * Analytics overview (`/admin/analytics/overview`): traffic volume, unique
 * identities, top links and referrers, and a security summary, for the
 * global time range. The identity and security numbers show "Not collected
 * yet" until tracking data exists; the lists that `analytics.overview` does
 * not carry show their unavailable state.
 */
export function AnalyticsOverviewPage() {
  return (
    <AnalyticsOverviewFrame title="Analytics Overview">
      {(view) => (
        <>
          <Section title="Traffic volume">
            <OverviewMetrics
              label="Traffic metrics"
              metrics={TRAFFIC_METRICS}
              view={view}
            />
            <RedirectsOverTime view={view} />
          </Section>
          <Section title="Unique identities">
            <OverviewMetrics
              label="Identity metrics"
              metrics={IDENTITY_METRICS}
              view={view}
            />
          </Section>
          <Section title="Top links and referrers">
            <TopLists />
          </Section>
          <Section title="Security summary">
            <OverviewMetrics
              label="Security metrics"
              metrics={SECURITY_METRICS}
              view={view}
            />
            <SuspiciousOverTime view={view} />
            <Card title="Recent suspicious events">
              <EmptyState
                title={
                  view.trackingCollected
                    ? 'No suspicious events to list'
                    : 'Not collected yet'
                }
                description="Individual events are listed here once visitor tracking records them."
              />
            </Card>
          </Section>
        </>
      )}
    </AnalyticsOverviewFrame>
  );
}
