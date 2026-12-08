# 03 - Tests

> Amended 2026-12-02 per ADR 0004 (amend).

**Parent task:** 03.0 Analytics Dashboard
**State:** ✅ Complete
**Depends on:** 02
**Blocks:** none

## Objective

Cover the `analytics.overview` command / route adapter and the dashboard
frontend, including the empty-database zero-state path called out in the exit
criteria. Backend admin tests follow `register_labeled_cpp_tests` with the
`admin__<stem>` target prefix
([ADR 0004 §13](/docs/adr/0004-admin-console-reconciliation.md)).

## Files to add

Frontend:

```text
web/admin/src/pages/DashboardPage.test.tsx
web/admin/src/components/analytics/MetricCard.test.tsx
web/admin/src/components/analytics/TimeSeriesChart.test.tsx
```

Backend (snake_case, numeric prefix; listed in `ADMIN_UNIT_SOURCES` /
`ADMIN_INTEGRATION_SOURCES`; target = `admin__<stem>`):

```text
tests/unit/admin/20_admin_analytics_service_test.cpp
tests/integration/admin/03_analytics_overview_api_test.cpp
tests/integration/admin/04_analytics_overview_empty_db_test.cpp
```

Transport-agnostic `analytics.overview` cases may also be added to the
conformance corpus where applicable (ADR 0004 §13).

## Requirements

1. `admin__20_admin_analytics_service_test` covers totals/series computation
   against fixture click events plus fixture identity/risk counts fed through
   the in-memory `IAdminAnalyticsRepository` (including at least one
   suspicious/risk case), and asserts the command-level result shape
   `{range,totals,series}` with the reconciled field names (no
   `range.granularity`, no `series.suspicious_events`).
2. `admin__03_analytics_overview_api_test` is an integration test against the
   real admin router with seeded data, asserting the full response shape and
   `read` enforcement (anonymous / `not_authorized` rejected via the common
   error format).
3. `admin__04_analytics_overview_empty_db_test` is an integration test against
   an empty database asserting zero totals and empty series with `200`, not an
   error. Keep it a **separate** file so CI reports it distinctly (named exit
   criterion).
4. `DashboardPage.test.tsx` renders against MSW-mocked overview data (reusing
   `web/admin/src/test/msw/handlers.ts` from task 01.0 subtask 04, extended with
   an `analytics.overview` handler) and asserts the widgets/charts render
   against the command field names; include a zero-state assertion.
5. `MetricCard.test.tsx` and `TimeSeriesChart.test.tsx` are focused unit tests
   for those two components in isolation.

## Constraints

- The empty-DB test stays a separate test file (not folded into the populated-DB
  test).
- Assert the reconciled bucket vocabulary (`hour|day|week`) and field names; no
  `minute`, no `validation_error`.

## Verification commands

Frontend, from `web/admin/`:

```bash
npm run lint
npm run typecheck
npm run test
npm run build
```

Backend, from the repo root (build only, never reconfigure the build dir):

```bash
cmake --build cmake-build --target admin__20_admin_analytics_service_test admin__03_analytics_overview_api_test admin__04_analytics_overview_empty_db_test
ctest --test-dir cmake-build -R "^admin__(20|03|04)_" --output-on-failure
```

## Success criteria

- [ ] All `admin__*` backend tests pass under CTest, including the empty-database
      case.
- [ ] All frontend tests pass under `npm run test`.
- [ ] Anonymous user cannot access the overview route (`admin__03_analytics_overview_api_test`).
- [ ] The overview response is covered by integration tests for both populated
      and empty databases, using the reconciled field names and bucket
      vocabulary.
