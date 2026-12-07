# 04 - Tests

> Amended 2026-12-02 per ADR 0004 and the Task 04.0 threat model (T-157..T-166).

**Parent task:** 04.0 URL Pair List and URL Pair Analytics
**State:** ✅ Complete
**Depends on:** 03
**Blocks:** none

## Objective

Cover the URL-pair list/detail/disable adapter (incl. the new path-template and
mutation route kinds), the `analytics.link*` commands (incl. the new
`analytics.link_events`), and the frontend pages — explicitly including the
read-only-cannot-disable permission case, the audit-on-disable assertion, the
hostile-slug corpus (T-157), the exact-slug events scoping (T-158), the
`client_id_hash` omission (T-159), the disable-stops-public-redirect guarantee
(T-161), and the audit-write-failure path (T-163). `UrlPairsAdminRepositoryTest`
is **removed** (there is no `UrlPairsAdminRepository`; URL-pair CRUD is `link.*`
commands — ADR 0004 §6).

## Files to add

Backend (C++; registered in `sources.cmake`, target prefix `admin__`). Stems
continue after the existing admin suites — unit after 23, integration after 15,
contract after 02:

```text
tests/unit/admin/24_analytics_links_command_test.cpp          # analytics.links result shape + batch (no N+1) merge
tests/unit/admin/25_link_analytics_service_test.cpp           # aggregation correctness + suspicious_pct
tests/unit/admin/26_url_pair_route_matching_test.cpp          # T-157 template matcher + hostile-slug corpus
tests/unit/admin/27_link_events_projection_test.cpp           # T-158/T-159 exact-slug scope + no client_id_hash
tests/integration/admin/16_url_pairs_api_test.cpp             # list/detail/mutation via the real admin router
tests/integration/admin/17_link_analytics_api_test.cpp        # analytics.link* routes incl. events
tests/integration/admin/18_read_only_cannot_disable_url_pair_test.cpp
tests/integration/admin/19_disable_stops_public_redirect_test.cpp   # T-161, through the public listener
tests/integration/admin/20_disable_audit_write_failure_test.cpp     # T-163
tests/contract/admin/03_admin_analytics_batch_counts_contract.cpp   # batch-by-slug reads, in-memory + SQL
```

Register unit files in `ADMIN_UNIT_SOURCES` (label `unit`), integration files in
`ADMIN_INTEGRATION_SOURCES` (label `integration`), and the contract file in the
admin contract list (label `contract`) via `register_labeled_cpp_tests` in
`CMakeLists.txt`; all yield `admin__<stem>` targets.

Frontend (`web/admin/`, vitest + MSW):

```text
web/admin/src/pages/UrlPairsPage.test.tsx            # extend: Actions column, disable flow, read-only hiding
web/admin/src/pages/LinkDetailPage.test.tsx
web/admin/src/components/analytics/RecentRedirectEventsTable.test.tsx
web/admin/src/components/analytics/DisableUrlPairDialog.test.tsx
```

## Requirements

1. `25_link_analytics_service_test` unit-tests aggregation correctness (redirect
   counts, last-redirect timestamps, `suspicious_pct` against zero and non-zero
   `tracking_event` risk data) against fixture repositories;
   `24_analytics_links_command_test` asserts the `analytics.links` result shape
   and the **single batch** (no N+1) distinct-count merge for a multi-slug page.
2. `26_url_pair_route_matching_test` drives the template matcher with a hostile
   `{slug}` corpus — `..`, `a/b`, `a%2fb`, `a%5cb`, `a%00`, a control byte, a
   trailing slash, a 65-byte segment, `admin` — each yielding `400 invalid_request`
   with **no** command executed; asserts `PATCH /url-pairs` (no slug) is not
   mis-routed, a wrong method on a known path returns `405` + `Allow`, exact
   routes win over templates, and a body `{"slug":...}` cannot override the path
   slug.
3. `27_link_events_projection_test` seeds `click_events` for slugs `ab` and `abc`
   (and a link whose domain contains `ab`), asserts `.../links/ab/events` returns
   **only** `ab`'s events (zero cross-match) newest-first, and pins the exact
   projection — `event_id, occurred_at, status_code, domain, referrer,
   user_agent` — with **no `client_id_hash`** for both Admin and read-only roles.
4. `16_url_pairs_api_test` / `17_link_analytics_api_test` drive the real admin
   router (`AdminRouterBuilder::buildAdminRouter`) with a seeded in-memory backend
   and an authenticated Admin session, asserting pagination, slug addressing, the
   mutation route, and all six `analytics.link*` routes.
5. `18_read_only_cannot_disable_url_pair_test` asserts a **read-only**
   (`ControlSet::User`) session receives `not_authorized` (not a silent no-op)
   from `PATCH /admin/api/v1/url-pairs/{slug}` with `{"enabled":false}`, and that
   an Admin session succeeds — enforced by the registry, not the adapter. Kept in
   its own file so CI surfaces a permission regression distinctly.
6. **T-161 (through the public listener).** `19_disable_stops_public_redirect_test`
   creates a link, confirms `GET /{slug}` on the **public** listener redirects,
   disables it via the admin PATCH, and asserts the public redirect is refused
   (not a redirect) within the asserted bound — for the in-memory backend and,
   where the suite can configure it, with the cache enabled. A documented note (in
   the test or spec) records the worst case: when the cache backend is unreachable,
   fail-open invalidation means the stale entry can serve until its TTL.
7. **T-163.** `20_disable_audit_write_failure_test` wires a failing audit
   repository, disables a link, and asserts the mutation still **succeeds**,
   `PersistentAuditSink::failure_count()` increments, and the
   `admin_audit_write_failed` marker is emitted with control-stripped fields.
8. At least one integration assertion confirms a successful disable writes an
   `admin_audit_log` row via `PersistentAuditSink` with **no** argument values or
   secrets (contract C6/C7).
9. `03_admin_analytics_batch_counts_contract` runs the batch-by-slug read against
   the in-memory and SQL `IAdminAnalyticsRepository` adapters, asserting the
   zero-state and (with fixture data, in-memory) correct per-slug merges.
10. Frontend: `UrlPairsPage.test.tsx` covers the Actions column, slug-based
    search, the non-optimistic/double-submit-protected disable flow, and that the
    disable control is hidden for a read-only mocked user.
    `LinkDetailPage.test.tsx` covers all detail sections from MSW-mocked
    sub-resource responses (including the `0`/empty risk pre-06.0 state).
    `RecentRedirectEventsTable.test.tsx` covers empty + populated states and that
    a `user_agent` of `<img src=x onerror=alert(1)>` renders as visible text (no
    script node). `DisableUrlPairDialog.test.tsx` covers the slug-named
    confirmation and the in-flight disabled button.

## Constraints

- Add any transport-agnostic `analytics.link*` cases to the conformance corpus
  (`tests/conformance/commands/`) where applicable **before** the handler-specific
  integration tests (ADR 0004 §13); run `python tools/conformance_lint.py` on each
  new corpus file.
- Carry the standing CSV-formula-injection note into Task 08.0 (export): neutralize
  a leading `= + - @` on `user_agent`/`referrer`/`domain` at raw-event export time
  (out of scope here, text-only rendering suffices for this Task).

## Verification commands

```bash
# backend admin suites
ctest --test-dir cmake-build -R "^admin__" --output-on-failure
# full regression, serially (memory note: never reconfigure cmake-build)
ctest --test-dir cmake-build --output-on-failure
# frontend
cd web/admin && npm run lint && npm run typecheck && npm run test && npm run build
cd web/admin && npm run e2e
```

## Success criteria

- [ ] All `admin__` backend tests above pass under CTest; the full regression is
      green run serially.
- [ ] Hostile-slug corpus, exact-slug events scoping, and `client_id_hash`
      omission are each asserted.
- [ ] A disabled link stops redirecting on the public listener within the
      asserted bound.
- [ ] Read-only user cannot disable a URL pair (backend-enforced); disable is
      confirmed audit-logged; an audit-write failure does not fail the mutation.
- [ ] All frontend tests pass under `npm run test` and `npm run e2e`.
