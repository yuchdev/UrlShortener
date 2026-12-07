import { MAX_EPOCH_SECONDS, TIME_BUCKETS } from '../model/analytics';
import type { AnalyticsOverview } from '../model/analyticsOverview';
import { z } from './schemas';

const count = z.number().int().min(0);

const epochSeconds = count.max(MAX_EPOCH_SECONDS);

const seriesPoint = z.looseObject({
  bucket_start: count,
  count,
});

/**
 * Development/test-only schema of the `analytics.overview` result (see
 * `SchemaLoader` in `queryApi.ts`); loaded with a dynamic import and never
 * shipped in the release bundle.
 *
 * Every documented key is required (an empty database still sends zeros,
 * never `null`); unknown keys are tolerated. `range.from` / `range.to` echo
 * the request and so never exceed the server's 4,000,000,000 cap. The
 * server always sends `tracking`, with a boolean `available`; the key is
 * optional here only to match the model's fallback for a body without it
 * (`isTrackingCollected`), which must stay reachable in development too.
 */
export const analyticsOverviewSchema: z.ZodType<AnalyticsOverview> =
  z.looseObject({
    range: z.looseObject({
      from: epochSeconds,
      to: epochSeconds,
      bucket: z.enum(TIME_BUCKETS),
    }),
    totals: z.looseObject({
      redirects: count,
      successful_redirects: count,
      failed_redirects: count,
      active_url_pairs: count,
      unique_visitor_profiles: count,
      unique_fingerprints: count,
      unique_ips: count,
      suspicious_events: count,
      bot_events: count,
      tampering_events: count,
      fingerprint_regeneration_attempts: count,
    }),
    series: z.looseObject({
      redirects: z.array(seriesPoint),
      suspicious: z.array(seriesPoint),
    }),
    tracking: z.looseObject({ available: z.boolean() }).optional(),
  });
