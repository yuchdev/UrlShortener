# Task 03.0 - Analytics Dashboard

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ⬜ Not started

## Scope

Implement the analytics-first dashboard (`/admin/dashboard`) and the analytics
overview page (`/admin/analytics/overview`) using real backend data, replacing
the placeholder `DashboardPage` shell from task 01.0. The default route after
login is `/admin/dashboard`. This is part of the milestone's MVP scope (see
[plan.md - Dependency graph](/docs/roadmap/0002-admin_console/plan.md)).

Per [ADR 0004 §6, §12](/docs/adr/0004-admin-console-reconciliation.md), the
backend is the **`analytics.overview` registry command** (not an
`AnalyticsController`/`AnalyticsQueryService`): `GET
/admin/api/v1/analytics/overview` is a thin route->command adapter. Totals are
sourced from the existing `IClickEventRepository::GetAggregateStats` (counts)
plus the new `IAdminAnalyticsRepository` (distinct visitor/fingerprint/IP and
risk counts over the identity/`tracking_event` tables). Time buckets are
`hour|day|week` (no `minute`).

## Subtasks

| # | Document | Status | Blocks |
|---|----------|--------|--------|
| 01 | [Backend analytics overview](01-backend-analytics-overview.md) | ✅ Complete | 02 |
| 02 | [Frontend dashboard UI](02-frontend-dashboard-ui.md) | ✅ Complete (mocked HTTP; reconciled with the real route in 03) | 03 |
| 03 | [Tests](03-tests.md) | ✅ Complete | none |

## Key constraints

- Depends on task 01.0 (admin listener, auth shell, `DashboardPage`
  placeholder, protected routing, `auth.me`, audit sink) and task 02.0
  (pagination/time-range primitives, query->`args_builder` translation,
  `PaginatedTable`/`DateRangePicker`/`GlobalFilterBar`, common error format) -
  do not re-implement either.
- **Identity and tracking tables arrive in tasks 05.0/06.0.** Until then,
  `analytics.overview` returns **real** values only for the click_events-sourced
  totals (`redirects`, `successful_redirects`, `failed_redirects`) and
  `active_url_pairs` (a link-metadata count); the distinct-identity and risk
  totals (`unique_visitor_profiles`, `unique_fingerprints`, `unique_ips`,
  `suspicious_events`, `bot_events`, `tampering_events`,
  `fingerprint_regeneration_attempts`) and the `series.suspicious` array read
  **`0`/empty** (not stubbed constants, not errors) via `IAdminAnalyticsRepository`
  until 05.0/06.0 populate the tables and extend its SQL implementation. This is
  expected and acceptable at this task's stage (ADR 0004 §12; plan.md Dependency
  graph).
- Counts come from `click_events` (the authoritative, hot-path redirect record,
  unchanged) and `tracking_event`/identity tables - **never** derived from
  mutable link rows. There is **no** `redirect_event` table (ADR 0004 §12).
- The command enforces `read` via `AccessGuard` inside the registry on the
  session-derived `ControlSet`; there is no permission middleware. Sensitive
  values (IP/fingerprint identifiers surfaced in any top-list) route through the
  `MaskingService` seam (full integration in task 08.0; plan.md C5/C6).
- Empty database renders a correct zero-state, not an error.
