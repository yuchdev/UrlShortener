# 01 - Backend Analytics Overview (`analytics.overview` command)

> Amended 2026-12-02 per ADR 0004 (superseded design replaced).

**Parent task:** 03.0 Analytics Dashboard
**State:** ✅ Complete
**Depends on:** 02.0 (query primitives); none within 03.0
**Blocks:** 02

## Objective

Implement the **`analytics.overview` registry command** and its thin
`GET /admin/api/v1/analytics/overview` route adapter: totals + time-series for
the dashboard and analytics-overview page, per
[ADR 0004 §6, §12](/docs/adr/0004-admin-console-reconciliation.md). This
replaces the superseded `AnalyticsController` / `AnalyticsQueryService` /
`AnalyticsOverviewDto` / `AnalyticsTimeseriesDto` / `AnalyticsTopListDto` /
`AnalyticsRepository` controller design, which is **dropped** (no
`src/admin/controllers/*` holding business logic, no `redirect_event` table).

## Files to add

Public headers under `include/url_shortener/`; sources under `src/`; every
`.cpp` listed in `sources.cmake` (snake_case, C++17).

```text
include/url_shortener/admin/commands/analytics_commands.hpp
src/admin/commands/analytics_commands.cpp
include/url_shortener/admin/service/admin_analytics_service.hpp
src/admin/service/admin_analytics_service.cpp
include/url_shortener/storage/i_admin_analytics_repository.hpp
src/storage/inmemory/inmemory_admin_analytics_repository.hpp
src/storage/inmemory/inmemory_admin_analytics_repository.cpp
src/storage/sql/sql_admin_analytics_repository.hpp
src/storage/sql/sql_admin_analytics_repository.cpp
```

## Files to modify

```text
src/admin/commands/admin_command_registration.cpp   # register analytics.overview
src/admin/http/admin_command_endpoints.cpp           # route GET /analytics/overview -> analytics.overview
                                                      # (create this adapter file here if 02.0 did not)
```

## Command contract (`analytics.overview`, ADR 0004 §6)

| Field | Value |
|---|---|
| Name | `analytics.overview` |
| Permission | `read` |
| Kind | sync |
| Args (ArgSpec) | `from?`, `to?` (epoch seconds), `bucket?` (`hour`\|`day`\|`week`, default `day`), `slug?`, `link_id?` |
| Result | `{ range{from,to,bucket}, totals{...}, series{ redirects[], suspicious[] } }` |

Route adapter: `GET /admin/api/v1/analytics/overview` percent-decodes
`from`/`to`/`bucket`/`timezone`/`slug`/`link_id` into a `commands::args_builder`
(via the task 02.0 `time_range`/`admin_query_translator` primitives), calls the
registry, and renders the result or a `makeApiErrorResponse` error. Buckets are
`hour|day|week` with the existing 366-day cap; `minute` is rejected with
`invalid_request`.

`totals` object (ADR 0004 §12 derivation):

| Field | Source (this task) |
|---|---|
| `redirects`, `successful_redirects`, `failed_redirects` | `IClickEventRepository::GetAggregateStats` (existing) - **real** |
| `active_url_pairs` | link-metadata count (`link.list status=active total`) - **real** |
| `unique_visitor_profiles`, `unique_fingerprints`, `unique_ips` | `IAdminAnalyticsRepository` distinct counts over `tracking_event`/identity tables - **`0` until 05.0/06.0 populate them** |
| `suspicious_events`, `bot_events` | `IAdminAnalyticsRepository` over `tracking_event.risk_level` + `fingerprint_signal` - **`0` until populated** |
| `tampering_events`, `fingerprint_regeneration_attempts` | `IAdminAnalyticsRepository` over `fingerprint_signal` / `fingerprint_regeneration_event` - **`0` until populated** |

`series.redirects[]` is `[{bucket_start, count}]` from `GetAggregateStats` time
buckets; `series.suspicious[]` is the same shape over risk events and is
**empty until 05.0/06.0 populate `tracking_event`**.

## `IAdminAnalyticsRepository` (port; `bool` + `*error`, ADR 0004 §12)

Defines the distinct-count / risk-count reads that are **not** on the hot-path
`IClickEventRepository` (which is **not** modified). Shape (illustrative):

```cpp
/// Distinct identity counts over tracking_event/identity tables for a range.
/// Returns false + *error on failure; expected conditions never throw.
bool distinctIdentityCounts(const AnalyticsRange& range,
                            IdentityCounts* out, std::string* error);

/// Risk-event counts (suspicious/bot/tampering/regeneration) for a range.
bool riskCounts(const AnalyticsRange& range, RiskCounts* out, std::string* error);

/// Suspicious-event time series for a range/bucket.
bool suspiciousSeries(const AnalyticsRange& range, Bucket bucket,
                      std::vector<SeriesPoint>* out, std::string* error);
```

> **Cross-task dependency (spec-level decision).** The identity and
> `tracking_event` tables (migration `007_admin_identity`) are created by Tasks
> 05.0/06.0, which run in parallel with 03.0. So in **this** task:
> - define the `IAdminAnalyticsRepository` port in full;
> - ship the **in-memory** adapter (used by tests to feed fixture counts);
> - ship the **SQL** adapter returning **`0`/empty** for all identity/risk reads
>   (it must not query tables that do not yet exist - detect their absence or
>   simply return zero);
> - have Tasks 05.0/06.0 **extend** the SQL adapter to real joins once
>   `007_admin_identity` exists.
>
> `analytics.overview` always sums the real click_events + link-count totals and
> overlays the (currently-zero) identity/risk totals, so the command is correct
> (sum of zero rows), never stubbed with a hardcoded non-zero constant, and
> never errors on an empty or pre-05.0 database.

`admin_analytics_service` composes `IClickEventRepository::GetAggregateStats`,
the link-count read, and `IAdminAnalyticsRepository`, and routes any surfaced
IP/fingerprint identifier through the `MaskingService` seam (narrow interface;
full integration in task 08.0 - do not hard-code "show everything").

## Constraints

- Counts come from `click_events` + `tracking_event`/identity only, **never**
  from mutable link rows.
- The command enforces `read` via `AccessGuard` inside `CommandRegistry::execute`
  on the session-derived `ControlSet`; no permission middleware, no per-endpoint
  auth code.
- An empty database returns zero totals and empty series with `200` - never an
  error or null field.
- Use the identity-table indexes (ADR 0004 §12) / `GetAggregateStats` buckets;
  do not full-scan `click_events` for the series.

## Tests (prefix `admin__`; see subtask [03](03-tests.md))

- `tests/unit/admin/20_admin_analytics_service_test.cpp` ->
  `admin__20_admin_analytics_service_test` - totals/series over fixture click
  events + fixture identity counts (in-memory `IAdminAnalyticsRepository`),
  including a suspicious/risk fixture case.
- `tests/integration/admin/03_analytics_overview_api_test.cpp` ->
  `admin__03_analytics_overview_api_test` - full response shape + `read`
  enforcement (anonymous/`not_authorized` rejected) against the admin router.
- `tests/integration/admin/04_analytics_overview_empty_db_test.cpp` ->
  `admin__04_analytics_overview_empty_db_test` - zero totals + empty series with
  `200` on an empty database (kept a separate file as a named exit criterion).

## Success criteria

- [ ] `analytics.overview` returns `{range,totals,series}` with the documented
      field names for a populated database; `GET /analytics/overview` adapts it.
- [ ] The identity/risk totals read `0` and `series.suspicious` is empty before
      05.0/06.0 populate the tables, with no error.
- [ ] Empty database -> zero totals + empty series + `200`.
- [ ] `read` is enforced; a request without it returns `not_authorized` in the
      common error format; `minute` bucket -> `invalid_request`.
- [ ] The series query uses `GetAggregateStats` buckets / an index, not a full
      scan (verified in `admin__20_admin_analytics_service_test`).
