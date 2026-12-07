# 05 - Tests

> Amended 2026-12-03 per the Task 05.0 threat model (T-167..T-185) and owner rulings.

**Parent task:** 05.0 Visitor, Fingerprint, and IP Explorer
**State:** ✅ Complete
**Depends on:** 04
**Blocks:** none

## Objective

Cover the four identity repositories (as **shared contract suites** run against
in-memory + SQLite + Postgres), the identity hashing/coarsening/schema
contracts, the `visitor.*`/`fingerprint.*`/`ip.*` command APIs (including the
Admin-only, values-free-audit, tighter-rate, no-hash-in-response, and
absent-not-null guarantees), the retention cleanup, and the explorer pages. Each
test maps to a named standing requirement of the Task 05.0 threat model. All
fixtures are synthetic and obviously fake (RFC 5737 `192.0.2.0/24`,
`198.51.100.0/24`, `203.0.113.0/24`; RFC 3849 `2001:db8::/32`; `example.com`
hosts; clearly-fake surrogate ids). No real-time sleeps in any test (drive
windows with `ManualClock`). The full ctest regression is run serially.

## Files to add

Backend — shared repository contract suites (`tests/contract/admin/`, label
`contract`, target prefix `admin__`; stems continue after the existing
`admin__02`; wire each adapter through the same runner pattern as
`tests/integration/sqlite/03_contract_suite_runner.cpp` /
`tests/integration/psql/05_contract_suite_runner.cpp`):

```text
tests/contract/admin/03_visitor_profile_repo_roundtrip.cpp
tests/contract/admin/04_fingerprint_repo_roundtrip.cpp
tests/contract/admin/05_ip_address_repo_roundtrip.cpp
tests/contract/admin/06_tracking_event_repo_roundtrip.cpp
```

Backend — command/API integration (`tests/integration/admin/`, label
`integration`, stems continue after the existing `admin__22`):

```text
tests/integration/admin/23_visitor_profiles_api_test.cpp
tests/integration/admin/24_fingerprints_api_test.cpp
tests/integration/admin/25_ips_api_test.cpp
tests/integration/admin/26_ip_masking_all_roles_test.cpp
tests/integration/admin/27_identity_readonly_authz_test.cpp
tests/integration/admin/28_identity_no_stored_hash_regression_test.cpp
tests/integration/admin/29_identity_read_audit_bounded_test.cpp
tests/integration/admin/30_identity_rate_budget_test.cpp
tests/integration/admin/31_identity_id_token_hostile_inputs_test.cpp
tests/integration/admin/32_identity_retention_cleanup_test.cpp
tests/integration/admin/33_identity_migration_007_test.cpp
```

Backend — unit (`tests/unit/admin/`, stems continue after the existing
`admin__30`):

```text
tests/unit/admin/31_identity_hasher_domain_separation_test.cpp
tests/unit/admin/32_ip_coarsening_test.cpp
tests/unit/admin/33_identity_schema_no_raw_identifier_column_test.cpp
tests/unit/admin/34_identity_forbidden_names_test.cpp
tests/unit/admin/35_identity_filters_exact_match_test.cpp
tests/unit/admin/36_identity_argspec_rejects_risk_fields_test.cpp
tests/fixtures/identity/                     # synthetic RFC 5737/3849 + example.com fixtures; fixture lint
```

Register the contract files in `ADMIN_CONTRACT_SOURCES`
(`register_labeled_cpp_tests(... "contract")`), the integration files in
`ADMIN_INTEGRATION_SOURCES`, and the unit files in the admin unit list; all yield
`admin__<stem>` targets. Add `tests/fixtures/identity/` to the fixture-lint
coverage.

Frontend (`web/admin/`, vitest + MSW; extend `web/admin/src/test/msw/handlers.ts`):

```text
web/admin/src/pages/VisitorProfilesPage.test.tsx
web/admin/src/pages/FingerprintsPage.test.tsx
web/admin/src/pages/IpAddressesPage.test.tsx
web/admin/src/components/privacy/MaskedIp.test.tsx
web/admin/src/components/analytics/FingerprintSignalsPanel.test.tsx
web/admin/src/pages/identityAdminOnly.test.tsx
web/admin/src/pages/identityNoWebStorage.test.tsx
```

Playwright e2e (real server binary): `e2e_35_admin_identity_explorer`.

## Standing-requirement → test map (every T-requirement is covered)

| Req | Summary | Named test(s) |
|---|---|---|
| 1 (T-167) | Admin-only; `User` → `not_authorized` on every identity route | `27_identity_readonly_authz_test` (all 15 routes), contract gate |
| 2 (T-168) | Surrogate id only; no `*_hash` in any response; hash filter → `invalid_request` | `28_identity_no_stored_hash_regression_test`, `35_identity_filters_exact_match_test` |
| 3 (T-169) | `ip_coarse` stored; `ip_hash` over coarse; domain-separated keys; rotation = new generation | `32_ip_coarsening_test`, `31_identity_hasher_domain_separation_test` |
| 4 (T-169/V-4) | Salt/subkeys never logged/serialized/in `system.info` | `31_identity_hasher_domain_separation_test` (system.info omits), secret-scan pass |
| 5 (T-170/V-7) | Exact-match bound filters only; no `LIKE`/prefix on a hash; `q` absent on identity lists; fixed `ORDER BY` | `35_identity_filters_exact_match_test` |
| 6 (T-171) | `{id}` grammar, decode-once, hostile-segment reject; relation is literal | `31_identity_id_token_hostile_inputs_test` |
| 7 (T-172) | Batched N-placeholder queries; no N+1/full scan | `06_tracking_event_repo_roundtrip` (per-slug batch), SQL review in `25_ips_api_test` |
| 8 (T-173) | `tracking.available` = enabled AND ≥1 row via `EXISTS`; counts exact (no k-anon) | `04_tracking_event_repo_roundtrip`/`06_*` (availability + exact counts) |
| 9 (T-174) | Values-free, bounded read audit (one row per session/command/window) | `29_identity_read_audit_bounded_test` |
| 10 (T-175) | `007` idempotent, atomic rollback, versioned, SQLite `0600` | `33_identity_migration_007_test` (SQLite + Postgres) |
| 11 (T-176) | Six table names in `k_forbidden_names`; `db.*` allowlist stays `links`/`click_events`/`jobs`; no identity `ITableSource` | `34_identity_forbidden_names_test` |
| 12 (T-177/V-4) | Identity hash refuses default/empty salt (06.0 writer carries the startup refusal) | `31_identity_hasher_domain_separation_test` (default-salt refusal); 06.0 subtask 05 covers the writer startup refusal |
| 13 (T-178) | Tighter identity rate budget trips `429` before the generic budget; keyed on session id | `30_identity_rate_budget_test` |
| 14 (T-179) | Retention deletes aged tracking rows, retains referenced summaries, respects floor, one summary audit row; no purge command exists | `32_identity_retention_cleanup_test` |
| 15 (T-180/V-9) | No command ArgSpec accepts `current_risk_*`/`*_count`/signal values; reads return the stored column (0/low pre-06.0) | `36_identity_argspec_rejects_risk_fields_test`, `23`/`24`/`25` zero-state assertions |
| 16 (T-181) | Opaque id in URL (client-validated); in-memory cache cleared on logout; masked components never reveal | `identityNoWebStorage.test.tsx`, `MaskedIp.test.tsx`, `e2e_35_admin_identity_explorer` |
| 17 (T-182) | Fixtures in documentation ranges; fixture lint | `tests/fixtures/identity/` fixture lint |
| 18 (T-183/V-8) | Referrer origin-only + control-stripped + rendered as text on every identity surface | `23`/`24`/`25` (backend projection), `FingerprintSignalsPanel.test.tsx`/`IdentityTimeline` (text render) |
| 19 (T-184) | Carried to Task 08.0 export (same `MaskingService`, no full hash, Admin-gated, audited) | *not in 05.0* — covered by Task 08.0 tests |
| 20 (T-185) | Masked-out/unavailable fields absent, not `null`, both roles | `26_ip_masking_all_roles_test`, `28_identity_no_stored_hash_regression_test` |

Additional structural guard: `33_identity_schema_no_raw_identifier_column_test`
enumerates the columns of all six identity/tracking tables and **fails if any
raw-identifier column is ever added** (asserts the column set equals the
documented set per table, so a stray `raw_ip`/`client_ip`/`canvas`/`*_raw`
column breaks the build).

## Requirements

1. The repository contract suites assert CRUD/upsert, paging/sort/enumerated
   filters, related queries, batched per-slug counts, and `isTrackingAvailable`
   identically on in-memory, SQLite, and Postgres adapters.
2. API integration tests drive the real admin router with seeded synthetic data
   and an Admin session, covering list/detail/related for all three identity
   types, and assert `not_authorized` for a `ControlSet::User` session on every
   identity route.
3. `26_ip_masking_all_roles_test` asserts **both** an Admin and a read-only
   session (when it can even reach a route — note identity routes are Admin-only,
   so the read-only path asserts `not_authorized`) and that no response carries a
   `null` masked-out field (absent-not-null). There is no `ips:read_full` case
   and no `ip_hash` in any response.
4. `28_identity_no_stored_hash_regression_test` drives **every** identity route
   and asserts no response, error, or audit row contains a `*_hash` substring or
   a full IP.
5. Frontend page tests cover pagination/filtering against MSW-mocked data; the
   Admin-only gating and 403 handling; and that no identity value reaches web
   storage and that logout empties the query cache.

## Constraints

- Keep the IP-masking test and the no-stored-hash regression isolated in their
  own files so a regression is distinguishable in CI from a general API
  regression.
- Backend tests verify masking/no-hash end-to-end (through the command result
  JSON), not just at a view-struct layer.
- No real-time sleeps; drive rate/retention windows with `ManualClock`.

## Verification commands

```bash
ctest --test-dir cmake-build -L "contract|integration|unit" -R "^admin__" --output-on-failure
cd web/admin && npm run lint && npm run typecheck && npm run test && npm run build && npm run e2e
```

## Success criteria

- [ ] All `admin__` contract, integration, and unit tests pass under CTest,
      including on SQLite and Postgres; the full regression runs serially.
- [ ] All frontend tests pass under `npm run test`; `e2e_35_admin_identity_explorer`
      passes against the real server.
- [ ] `26_ip_masking_all_roles_test` passes: coarse IP only, absent-not-null.
- [ ] `28_identity_no_stored_hash_regression_test` passes: no `*_hash` and no
      full IP in any response, error, or audit row across all identity routes.
- [ ] `27_identity_readonly_authz_test` passes: every identity route returns
      `not_authorized` to a read-only session.
- [ ] `33_identity_schema_no_raw_identifier_column_test` fails the build if a
      raw-identifier column is added; `34_identity_forbidden_names_test` keeps the
      `db.*` allowlist at `links`/`click_events`/`jobs`.
