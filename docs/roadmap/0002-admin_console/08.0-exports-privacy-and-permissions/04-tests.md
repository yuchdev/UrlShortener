# 04 - Tests

> Amended 2026-12-05 per the Task 08.0 threat model (T-219..T-233) and rulings
> D1-D5: enumerates the test each threat requires, with reserved `admin__`
> stems. Reserved ranges: `tests/unit/admin/80-89`,
> `tests/integration/admin/80-89` (both free — existing unit up to 49 and 70-79;
> existing integration up to 30), `tests/e2e/scripts` section `37`.

**Parent task:** 08.0 Exports, Privacy, and Permissions
**State:** ✅ Complete
**Depends on:** 03
**Blocks:** none

## Objective

Cover `MaskingService`/`PrivacyPolicy`, the export-policy raise + caps, the CSV
formatter, the `export.*` job commands over the admin router, the D3 result
authorization, transport isolation, store-contention bounds, audit completeness,
the Settings secret denylist, and the frontend export/privacy UI.

## Files to add

Backend (CTest prefix `admin__` via `register_labeled_cpp_tests`; append each
`.cpp` to the matching `ADMIN_*` list in `sources.cmake`):

```text
tests/unit/admin/80_masking_service_test.cpp               -> admin__80_masking_service_test
tests/unit/admin/81_privacy_policy_test.cpp                -> admin__81_privacy_policy_test
tests/unit/admin/82_export_policy_test.cpp                 -> admin__82_export_policy_test
tests/unit/admin/83_export_formatter_test.cpp              -> admin__83_export_formatter_test
tests/unit/admin/84_export_job_registry_test.cpp           -> admin__84_export_job_registry_test
tests/integration/admin/80_export_api_test.cpp             -> admin__80_export_api_test
tests/integration/admin/81_readonly_cannot_export_raw_events_test.cpp -> admin__81_readonly_cannot_export_raw_events_test
tests/integration/admin/82_export_audit_log_test.cpp       -> admin__82_export_audit_log_test
tests/integration/admin/83_export_result_authz_test.cpp    -> admin__83_export_result_authz_test
tests/integration/admin/84_export_events_projection_test.cpp -> admin__84_export_events_projection_test
tests/integration/admin/85_export_store_contention_test.cpp -> admin__85_export_store_contention_test
tests/integration/admin/86_settings_secret_scan_test.cpp   -> admin__86_settings_secret_scan_test
tests/integration/admin/87_export_transport_isolation_test.cpp -> admin__87_export_transport_isolation_test
tests/integration/admin/88_export_rate_budget_test.cpp     -> admin__88_export_rate_budget_test
```

Frontend (`web/admin/`, Vitest; run with `npm run test`):

```text
web/admin/src/components/admin/ExportDialog.test.tsx
web/admin/src/components/admin/ExportButton.test.tsx
web/admin/src/pages/SettingsPage.test.tsx
web/admin/src/components/privacy/PrivacyNotice.test.tsx
```

E2E (POSIX shell under `tests/e2e/scripts/`; reserved **section 37** — exports +
settings privacy — next free after 36).

## Tests per threat

| Threat / ruling | Test(s) | Asserts |
|---|---|---|
| T-219 / D3 | `admin__83_export_result_authz_test` | A read-only session that knows an Admin `export.events` job id gets `not_authorized` (not the body); a session cannot read another session's export job; an unknown/foreign id is `not_found`. |
| T-220 / D2 | `admin__84_export_events_projection_test` | An `export.events` result contains no `client_id_hash` and no `*_hash`; a slug-less dump is row-capped; a parity assertion vs `analytics.link_events` columns. |
| T-221 | `admin__80_masking_service_test` | Behaviour-preserving characterization: task 05.0/04.0 identity/event output byte-identical after the `MaskingService` rewire; absent-not-null; `ip_coarse` form; no hash. |
| T-222 | `admin__80_masking_service_test` + `admin__84_export_events_projection_test` | Export rows == live-read bytes for equal inputs; `clickEventColumns` is the single path. |
| T-223 | `admin__83_export_formatter_test` | CSV cell with a `= + - @`/TAB/CR-leading referrer/tag is neutralised (leading `'`) on top of RFC-4180 quoting; JSON masks absent-not-null. |
| T-224 | `admin__85_export_store_contention_test` | A max-range `export.events` runs in bounded batches while an admin login + its audit row succeed concurrently (mirrors the Task 06.0 flood test). |
| T-225 / D1 | `admin__80_export_api_test` | An `export.*`/`link.export` body with a `path` arg is refused; only inline `data` is produced; no file written. |
| T-226 | (no route) | No `GET` export-download route exists — asserted by the absence of a registered route and the SPA Blob path (frontend). |
| T-227 | `admin__87_export_transport_isolation_test` | `export.analytics`/`export.events` answer `command.not_found` on `cmd`/`serve-stdio`/`tui`/public REST. |
| T-228 / D4 | `admin__82_export_audit_log_test` | Submit, completion, failure and retrieval rows all present, values-free (names only). |
| T-229 / D5 | `admin__86_settings_secret_scan_test` | `GET /settings` contains the allowlisted privacy keys and **none** of the salt / Fingerprint Pro key / CSRF key / DSN / TLS path / admin-data-dir / bind address. |
| T-230 | `admin__83_export_result_authz_test` | A retrieved export body is gated by the creating permission (covered with T-219). |
| T-231 | frontend `PrivacyNotice.test.tsx` | The notice states the accepted exact-count residual (no backend test; accepted residual). |
| T-232 / G9 | `admin__88_export_rate_budget_test` | A burst of export POSTs over one session hits `429 rate_limited` (mutation budget); a second concurrent export returns `busy`, not a second run. |
| T-233 | `admin__80_export_api_test` | An over-cap export returns the explicit error with no partial body. |
| perm raise + caps | `admin__82_export_policy_test` | `export.analytics` allowed for `read`; `export.events` requires `write` (refused `not_authorized` for `User`); the pinned range/row/inline caps are enforced. |

## Requirements

1. `82_export_policy_test` covers the permission raise and the pinned caps:
   `export.analytics` allowed for `read` (admin + read-only); `export.events`
   requires `write` (admin only), refused `not_authorized` for a `User` session;
   range cap, per-kind row cap and inline cap enforced.
2. `80_masking_service_test` / `81_privacy_policy_test` cover the uniform
   coarse/masked-IP + surrogate + hash-only matrix (ADR 0004 §11), absent-not-null,
   the absence of any full-IP branch, and the byte-identical characterization
   (T-221).
3. `80_export_api_test` covers `export.analytics` (csv+json), `link.export`, and
   `export.events` (as admin) succeeding and returning a `j-` id, the `path`
   refusal, the over-cap error, and the `GET /settings` happy path.
4. `81_readonly_cannot_export_raw_events_test` asserts a read-only session cannot
   **create** an `export.events` export regardless of any other permission;
   `83_export_result_authz_test` asserts it cannot **read** one (D3).
5. `82_export_audit_log_test` asserts the submit, completion, failure and
   retrieval rows all appear in `admin_audit_log` with no argument values.
6. `84_export_events_projection_test` asserts the exported event rows carry no
   `client_id_hash`/`*_hash` and match the `analytics.link_events` projection
   (live == export).
7. Frontend tests cover `ExportDialog` hiding the raw (`redirect-events`) type
   for a non-`write` user, the inline Blob download, the over-cap error surface,
   `SettingsPage` rendering the privacy fields read-only, and `PrivacyNotice`
   stating the residual.

## Constraints

- Keep the read-only-raw-export-denial, the result-authz, the store-contention
  and the export-audit-log tests in their own files (explicit isolation).
- At least one integration assertion confirms exported IP/fingerprint/event data
  is masked identically to the live API (same `MaskingService`).

## Success criteria

- [ ] All backend tests pass under CTest (`ctest --test-dir cmake-build -R
      '^admin__8' --output-on-failure`).
- [ ] All frontend tests pass under `npm run test`.
- [ ] Read-only user cannot create **or** read a raw redirect-event export.
- [ ] Every export submit/completion/failure/retrieval is in `admin_audit_log`.
- [ ] Exported identity/event data is masked as required in at least one
      integration assertion, and carries no `*_hash`.
- [ ] `GET /admin/api/v1/settings` leaks no named secret.
</content>
