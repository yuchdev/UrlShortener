# 02 - Frontend Dashboard UI

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent task:** 03.0 Analytics Dashboard
**State:** ✅ Complete
**Depends on:** 01
**Blocks:** 03

## Objective

Replace the task 01.0 `DashboardPage` placeholder with the real analytics-first
dashboard, plus the analytics-overview page, backed by `GET
/admin/api/v1/analytics/overview` (the `analytics.overview` command).

## Files to add

```text
web/admin/src/api/analyticsApi.ts
web/admin/src/model/analytics.ts
web/admin/src/components/analytics/MetricCard.tsx
web/admin/src/components/analytics/TimeSeriesChart.tsx
web/admin/src/components/analytics/TopListCard.tsx
web/admin/src/components/analytics/RiskBadge.tsx
web/admin/src/components/analytics/StatusBadge.tsx
web/admin/src/pages/DashboardPage.tsx
web/admin/src/pages/AnalyticsOverviewPage.tsx
```

## Requirements

1. `analyticsApi.ts` calls the overview endpoint through the shared `apiClient`
   (task 01.0) using the `TimeRange` query shape (task 02.0: `from`, `to`,
   `bucket` ∈ `'hour'|'day'|'week'`, `timezone`); query key `['analytics',
   'overview', filters]` with a 30s stale time.
2. The response is the `analytics.overview` result shape (field names exactly):

   ```ts
   interface AnalyticsOverview {
     range: { from: number; to: number; bucket: 'hour' | 'day' | 'week' };
     totals: {
       redirects: number; successful_redirects: number; failed_redirects: number;
       active_url_pairs: number;
       unique_visitor_profiles: number; unique_fingerprints: number; unique_ips: number;
       suspicious_events: number; bot_events: number;
       tampering_events: number; fingerprint_regeneration_attempts: number;
     };
     series: {
       redirects: { bucket_start: number; count: number }[];
       suspicious: { bucket_start: number; count: number }[];
     };
   }
   ```

   Render against these names - the superseded `range.granularity` /
   `series.suspicious_events` names are gone.
3. Dashboard metric widgets (from `totals`): Total redirects, Successful
   redirects, Failed redirects, Unique visitor profiles, Unique fingerprints,
   Unique IPs, Active URL pairs, Suspicious events, Bot-like events, Fingerprint
   regeneration attempts.
4. Dashboard charts: Redirects over time (`series.redirects`), Suspicious events
   over time (`series.suspicious`); top-N lists (top URL pairs, top referrers)
   degrade gracefully to empty until later tasks supply them.
5. `TimeSeriesChart` and `TopListCard` are the only two ECharts wrappers this MVP
   page needs - do not call ECharts directly from `DashboardPage`.
6. `AnalyticsOverviewPage` at `/admin/analytics/overview` covers traffic volume,
   unique-identity counts, top links, top referrers, and a security summary
   (recent suspicious events). The identity/risk sections render their zero-state
   until Tasks 05.0/06.0 populate the data (expected; see task README).
7. The `DateRangePicker` (task 02.0) controls both pages' queries;
   loading/empty/error states use the task 01.0/02.0 shared primitives.
8. Charts must be responsive (no fixed pixel widths breaking on narrow
   viewports).

## Constraints

- `/admin/dashboard` remains the default post-login redirect (set in task 01.0
  subtask 03) - do not change it to `/admin/url-pairs`.
- Do not fetch the overview for a user lacking `read` - route guard /
  `PermissionGate` first (both `admin` and `read-only` roles hold `read`, so
  both see the dashboard).
- The bucket selector offers only `hour|day|week` (no `minute`).
- Render only what the backend sends; never reconstruct masked IP/fingerprint
  values.

## Verification commands

Run from `web/admin/`:

```bash
npm run lint
npm run typecheck
npm run test
npm run build
```

## Success criteria

- [ ] Dashboard loads after login with the required widgets and charts bound to
      the `analytics.overview` field names.
- [ ] Date/bucket changes refetch dashboard data (query key includes filters);
      the bucket selector has no `minute` option.
- [ ] Empty database renders zero metrics and empty series without an error
      state.
- [ ] Read-only user can view the dashboard.
- [ ] Charts render responsively across a desktop and a narrow viewport.
