# 05 - Tests

> Amended 2026-12-03 per the Task 07.0 threat model (T-186..T-203) and rulings.

**Parent task:** 07.0 Console Users and Audit Log
**State:** ✅ Complete
**Depends on:** 03, 04
**Blocks:** none

## Objective

Cover `user.*` management, the `audit.list` read side + retention +
`IAdminAuditRepository`, both frontend pages, the secret-argument mechanism, and
the real-browser/real-server read-only restrictions. Every numbered threat-model
requirement maps to a named test (table below).

## Test numbering (reserved range)

Numeric prefixes **70-79** are reserved for Task 07.0 in each admin test group so
Tasks 05.0 and 07.0 cannot collide (Task 05.0 takes the next free numbers after
unit 30 / integration 22 / contract 02; Task 07.0 uses 70-79 under
`tests/{unit,integration,contract}/admin/`, targets `admin__<stem>` via
`register_labeled_cpp_tests`). Append each `.cpp` to the matching
`ADMIN_*` / `CONTRACT_ADMIN_SOURCES` list in `sources.cmake`. No real-time sleeps
in any test (use `ManualClock` and the injected retention clock).

### Backend

```text
tests/unit/admin/70_user_commands_test.cpp                 -> admin__70_user_commands_test
tests/unit/admin/71_user_management_service_test.cpp       -> admin__71_user_management_service_test
tests/unit/admin/72_username_grammar_and_token_test.cpp    -> admin__72_username_grammar_and_token_test
tests/unit/admin/73_audit_view_projection_test.cpp         -> admin__73_audit_view_projection_test
tests/unit/admin/74_audit_retention_job_test.cpp           -> admin__74_audit_retention_job_test
tests/unit/admin/75_secret_arg_mechanism_test.cpp          -> admin__75_secret_arg_mechanism_test
tests/contract/admin/70_admin_audit_repository_contract.cpp-> admin__70_admin_audit_repository_contract
tests/integration/admin/70_console_users_api_test.cpp      -> admin__70_console_users_api_test
tests/integration/admin/71_audit_list_api_test.cpp         -> admin__71_audit_list_api_test
tests/integration/admin/72_readonly_cannot_manage_users_test.cpp -> admin__72_readonly_cannot_manage_users_test
tests/integration/admin/73_public_rest_refuses_manage_users_test.cpp -> admin__73_public_rest_refuses_manage_users_test
tests/integration/admin/74_local_transport_no_user_commands_test.cpp -> admin__74_local_transport_no_user_commands_test
tests/integration/admin/75_last_admin_concurrency_test.cpp -> admin__75_last_admin_concurrency_test
tests/integration/admin/76_session_revocation_test.cpp     -> admin__76_session_revocation_test
tests/integration/admin/77_no_secret_in_sinks_test.cpp     -> admin__77_no_secret_in_sinks_test
```

### Frontend (`web/admin/`, Vitest; `npm run test`)

```text
web/admin/src/pages/ConsoleUsersPage.test.tsx
web/admin/src/pages/AuditLogPage.test.tsx
web/admin/src/components/admin/CreateConsoleUserDialog.test.tsx
web/admin/src/components/audit/AuditLogTable.test.tsx      # untrusted-text + source-presence rendering
```

### E2e (real server + real browser; mandatory, ruling 11)

```text
web/admin/e2e/console-users.spec.ts        # Admin create/disable/enable/reset/role flows in a browser
web/admin/e2e/readonly-permissions.spec.ts # the real read-only restrictions (see below)
tests/e2e/scripts/e2e_35_admin_readonly_user.sh  # process-level: create a read-only user via the API, assert refusals against the real server
```

Transport-agnostic admin command cases (`user.*`, `audit.list`) are added to the
conformance corpus where applicable (`tests/conformance/commands/`), using
**synthetic** passwords only.

## Threat-model requirement -> test map (every numbered requirement)

| Req (threat model §Requirements) | Test |
|---|---|
| 1 [T-186] last active Admin cannot be disabled/demoted; `BEGIN IMMEDIATE` atomicity | `admin__71` (unit guard) + `admin__75_last_admin_concurrency` (two Admins demote each other; exactly one succeeds) |
| 2 [T-187] disable/reset/set_role revoke; self-reset revokes actor; enable never resurrects; next request `401`/privilege-dropped | `admin__76_session_revocation` |
| 3 [T-188] no password/hash in any log/trace/audit/response; zeroisation; synthetic fixtures | `admin__75_secret_arg_mechanism` + `admin__77_no_secret_in_sinks` (seeds a distinctive password, greps every sink) |
| 4 [T-189] password 12..1024 bytes; violation -> `invalid_request` naming the field | `admin__70_user_commands` |
| 5 [T-190] three boundaries: public REST refusal (loopback Admin too), local-transport `command.not_found`, admin `User` session `not_authorized` | `admin__73_public_rest_refuses_manage_users`, `admin__74_local_transport_no_user_commands`, `admin__72_readonly_cannot_manage_users` |
| 6 [T-191] username grammar in handler + store + `{username}` token + CLI; lower-cased-unique; non-reusable | `admin__71`, `admin__72_username_grammar_and_token` |
| 7 [T-192] `audit.list` is Admin-only (`manage_users`); read-only refused | `admin__72`, `admin__71_audit_list_api` |
| 8 [T-193] no raw/truncated `source_ip_hash` in `AuditView`/SPA (presence only) | `admin__73_audit_view_projection` + `AuditLogTable.test.tsx` |
| 9 [T-194] retention: time-only bounded delete, floor refuses `<=0`/`<30`, one summary row/pass, `auth_audit_log` parity, `ManualClock` | `admin__74_audit_retention_job`, `admin__70_admin_audit_repository_contract` (`deleteOlderThan`) |
| 10 [T-195] self-disable/self-demote respect T-186, evict actor; SPA bounces on `401`/`403` with cache purge | `admin__76` (backend evict) + `ConsoleUsersPage.test.tsx` (confirm/self/bounce) |
| 11 [T-196] closed-set ArgSpecs; strict two-value role enum; junk role + extra member -> `invalid_request` | `admin__70_user_commands` |
| 12 [T-197] SPA renders every audit cell as untrusted text; failed-login username kept capped | `AuditLogTable.test.tsx` + `admin__71_audit_list_api` |
| 13 [T-200] password not in query cache/URL/logs; `autocomplete="new-password"`; no optimistic state; dialogs name target/self; filters validated; `429` not hidden | `CreateConsoleUserDialog.test.tsx`, `ConsoleUsersPage.test.tsx` |
| 14 [T-203] `user.*` audit `target_id` = opaque id; addressing arg `username` excluded from `metadata_json.fields` | `admin__70_console_users_api` (reads the row back via `audit.list`) |
| 15 [required e2e] read-only user created via console/API; real-browser refusals | `e2e_35_admin_readonly_user.sh` + `readonly-permissions.spec.ts` |
| 16 [T-186/T-187] last-admin atomicity under concurrency; immediate privilege drop + revocation | `admin__75_last_admin_concurrency`, `admin__76_session_revocation` |
| 17 [T-194] retention `ManualClock` floor + summary row | `admin__74_audit_retention_job` |

## Mandatory read-only e2e (ruling 11)

This Task is the **first** that can create a read-only console user, so it proves,
against the **real** admin router (not mocks), what Tasks 01.0-04.0 could only
assert against MSW:

1. Create a read-only user through `user.create` (process-level via the API, then
   the browser logs in as that user).
2. Read-only login succeeds and lands on `/admin/dashboard`.
3. No Console Users and no Audit Log navigation is present for the read-only user.
4. Every `user.*` route returns `not_authorized`.
5. URL-pair mutations (`PATCH /admin/api/v1/url-pairs/{slug}`) return
   `not_authorized`.
6. `status=all` and `status=deleted` are refused on both link lists for the
   read-only role.
7. `audit.list` (`GET /admin/api/v1/audit-log`) returns `not_authorized` for the
   read-only role.
8. (After Task 05.0 lands) identity routes (`visitor.*`/`fingerprint.*`/`ip.*`)
   are refused for the read-only role.

Note for earlier Tasks: the read-only cases in the Task 01.0-04.0 e2e harnesses
(`web/admin/e2e/`) should switch from mocked read-only sessions to this real path
once Task 07.0 lands.

## Requirements

1. `admin__70_user_commands` covers each `user.*` producing the documented
   user-summary (no hash, no opaque id, no credential), the strict role mapping,
   closed-set rejection of unknown members and junk roles, and the 12..1024-byte
   password rule (`invalid_request` naming the field only).
2. `admin__71_user_management_service` covers `enableUser`/`setUserRole`/
   `resetPassword`/`deactivateUser` incl. `AccessDeniedError` without
   `manage_users`, lower-casing, non-reuse of a disabled username, and the
   last-admin guard.
3. `admin__72_username_grammar_and_token` covers the canonical grammar and the
   `{username}` token validator (decode-once, reject separators/NUL/control/
   dot-segments, reserved words, lower-casing) and confirms the first-admin CLI
   uses the same grammar.
4. `admin__73_audit_view_projection` asserts `AuditView` omits `source_ip_hash`
   (presence only), carries `fields` names only, and never a value or secret.
5. `admin__74_audit_retention_job` uses a `ManualClock`-driven clock: deletes
   beyond the floor in bounded batches, refuses `<=0`/`<30` at startup, emits one
   summary row per trail per pass, covers `auth_audit_log` parity, and a failing
   delete does not block requests.
6. `admin__75_secret_arg_mechanism` asserts a `secret`-marked arg's value never
   appears in `result_json`, an error message, the audit field names (names only),
   or the digest; that a secret arg is rejected on a job/async descriptor at
   registration; and that `ArgsView` scrubs secret members.
7. `admin__70_admin_audit_repository_contract` is the shared contract suite
   (in-memory + SQLite + Postgres where configured): append, query/filter/page,
   newest-first, and `deleteOlderThan` bounded batches + count.
8. `admin__70_console_users_api` / `admin__71_audit_list_api` are integration
   tests against the real admin router (session + CSRF) covering CRUD/role/disable/
   enable/reset, the audit `target_id` = opaque id + `fields` excluding
   `username`, and paginated+filtered Admin-only `audit.list` that never returns a
   raw IP or secret.
9. `admin__72`/`admin__73`/`admin__74` keep the read-only-denial, public-REST-
   refusal, and local-transport-isolation assertions in their own files.
10. `admin__77_no_secret_in_sinks` seeds a distinctive password through
    `user.create`/`user.reset_password` and greps every sink (application log,
    `admin_audit_log`, `auth_audit_log`, the HTTP responses, any trace) to prove
    neither the password nor a hash appears.
11. Frontend tests cover page rendering, create-user dialog validation (12..1024,
    `autocomplete="new-password"`, cleared on settle, not in cache), read-only nav
    hiding (both pages), audit untrusted-text + source-presence rendering, and the
    mid-session bounce.

## Constraints

- Keep read-only-denial, public-REST-refusal, and local-transport-isolation tests
  in their own files (explicit isolation).
- No test asserts the presence of a bespoke `AuditLogger` or `audit_log` table -
  the write path is `PersistentAuditSink` + `admin_audit_log` (Task 01.0).
- Committed conformance/MSW fixtures use **synthetic** passwords only; no realistic
  secret is ever committed.
- The full ctest regression is run serially; no real-time sleeps.

## Success criteria

- [ ] All backend tests pass (`ctest --test-dir cmake-build -R '^admin__7'
      --output-on-failure`) and every numbered threat-model requirement maps to a
      green test (table above).
- [ ] All frontend tests pass under `npm run test`; e2e passes under
      `npm run e2e` and the process-level `e2e_35` script.
- [ ] `manage_users` works over the admin transport and is refused over the public
      REST command API and on the local transports.
- [ ] `audit.list` is Admin-only, searchable, paginated, and never returns a raw
      IP or secret; the no-secret-in-sinks regression is green.
