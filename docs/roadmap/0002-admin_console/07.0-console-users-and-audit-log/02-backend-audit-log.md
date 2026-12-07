# 02 - Backend Audit Log (read side + retention)

> Amended 2026-12-03 per the Task 07.0 threat model (T-186..T-203) and rulings.

**Parent task:** 07.0 Console Users and Audit Log
**State:** ✅ Complete
**Depends on:** Task 01.0 (audit WRITE foundation: `admin_audit_log` migration +
`admin::PersistentAuditSink` installed as the admin runtime's
`commands::IAuditSink`, plus the transport login/logout/permission-denied writers
and `recordTransportEventBounded`), Task 02.0 (route->command adapter, pagination)
**Blocks:** 04

## Objective

Deliver the **read** side of the single admin audit trail and its **retention**:

1. The `audit.list` registry command (Admin-only) over the already-shipped
   `IAdminAuditRepository::query`, with a privacy-reduced console projection.
2. A **time-only, bounded** retention delete on `IAdminAuditRepository` and a
   parallel one on the broker's `AuthAuditLogRepository`, run by a new background
   retention job with an injected clock and an anti-wipe floor.

The audit WRITE path is **not** built here - ADR 0004 §8 puts
`admin::PersistentAuditSink` + the `admin_audit_log` migration in Task 01.0. The
as-built `IAdminAuditRepository` already provides `append` and `query`
(`AdminAuditQuery`/`AdminAuditPage`); this subtask adds the read command, the
projection, and the delete path.

## Files to add / modify

```text
include/url_shortener/storage/i_admin_audit_repository.hpp   # modify: add deleteOlderThan (write side, NOT reachable from audit.list)
src/storage/inmemory/admin_audit_repository.cpp              # modify: deleteOlderThan
src/storage/sql/admin_audit_repository.cpp                   # modify: deleteOlderThan (SQLite + Postgres via SqlDialect)
include/url_shortener/security/auth_audit_log_repository.hpp # modify: bounded deleteOlderThan on the broker log
src/security/auth_audit_log_repository.cpp                   # modify
include/url_shortener/admin/commands/audit_commands.hpp      # add: audit.list descriptor + handler + AuditView projection
src/admin/commands/audit_commands.cpp                        # add
src/admin/commands/admin_command_registration.cpp            # modify: register audit.list
src/admin/http/admin_command_endpoints.cpp                   # modify: GET /admin/api/v1/audit-log row + bounded read-audit
include/url_shortener/admin/service/admin_audit_retention_job.hpp  # add: retention job (decoupled from IClickEventRepository)
src/admin/service/admin_audit_retention_job.cpp              # add
core/config.hpp + src/cli_parser.cpp                         # add: --admin-audit-retention-days (+ floor validation at startup)
```

No new migration here: `admin_audit_log` ships as `006_admin_audit_log` in Task
01.0. Every new `.cpp` is appended to the matching `sources.cmake` list.

## New / extended types and functions

### Retention delete on the read port (T-194, ruling 7)

Deletion is the only mutation path on an otherwise append-only trail, so it is
**time-only and operator-uninfluenced** and lives on the write side of the port,
never reachable from `audit.list`:

```cpp
/// Deletes rows strictly older than @p cutoff_epoch_s, at most @p max_rows per
/// call (bounded batch so a pass never holds the single SQLite writer long).
/// Time-only: no filter, no predicate, no "delete all" - the caller is the
/// retention job, never a command. @param[out] deleted receives the number
/// removed. @return false and sets *error on a backend failure.
virtual bool deleteOlderThan(std::int64_t cutoff_epoch_s,
                             std::size_t max_rows,
                             std::size_t* deleted,
                             std::string* error) = 0;
```

The same shape is added to `AuthAuditLogRepository` (the broker's `auth_audit_log`
in `admin_auth.db`), which today has only `append` - this closes its unbounded
growth (ruling 7, `auth_audit_log` parity). Both run against the existing
`created_at`/`occurred_at` indexes.

### Retention job (`admin::AdminAuditRetentionJob`)

A new background job, **decoupled** from `IClickEventRepository`/`AnalyticsConfig`
(unlike `analytics::RetentionCleanupJob`, which is hard-coupled to those):

- Constructed with `IAdminAuditRepository&`, `AuthAuditLogRepository&`, the
  retention-days setting, a bounded batch size, an injected
  `Clock = std::function<std::int64_t()>` (default system clock; tests inject a
  `ManualClock`-driven lambda), and a reference to the `PersistentAuditSink` (to
  write the per-pass summary row).
- `Run() noexcept` computes `cutoff = now - retention_days*86400`, loops
  `deleteOlderThan(cutoff, batch, ...)` on each trail until a pass removes fewer
  than `batch` rows (or an error), then emits **one** summary row per trail into
  `admin_audit_log` (action `admin.audit_retention`, `metadata_json` = count +
  cutoff + trail name, **count only**, never per-row). A delete failure is logged
  and never blocks requests (`noexcept`).
- **Threading / connection**: the job runs off the request path (a periodic timer
  in the composition root) and the SQL adapter uses its **own** session/connection
  so a long delete does not contend with admin request handling on the
  single-writer SQLite connection. State this in the job's Doxygen.
- **Anti-wipe floor (startup validation)**: `--admin-audit-retention-days`
  defaults **365** and has a hard **minimum floor of 30**. A value `<= 0`,
  negative, or `< 30` is **refused at startup** (fail fast, like other
  security-load-bearing flags) - there is no "delete everything" and no
  future-cutoff path. One flag governs both trails with the same floor.

### `audit.list` command (ADR 0004 §6; Admin-only, ruling 6)

| Command | Perm | Kind | Args (ArgSpec, closed set) | Result |
|---|---|---|---|---|
| `audit.list` | `manage_users` | sync | `from?`,`to?`,`user?`,`action?`,`result?`,`target_type?`,`target_id?`,`offset?`/`page?`,`limit?`/`page_size?` | `{ items:[AuditView], total }` |

**Permission is `manage_users` (Admin-only), not `read`.** Justification
(ruling 6, T-192): the trail is auth-adjacent - it aggregates who logged in and
failed, which Admin created/disabled/demoted whom, `source_ip_hash`, and
attacker-seeded failed-login usernames - so it is the console's security-operations
log and must align with "who may administer security" rather than "who may read
resources". Within the as-built four-permission model (`read < write < migrate <
manage_users`), `manage_users` is the Admin-only permission whose semantics match
("operator security administration"); `write`/`migrate` are also Admin-only but
carry the wrong meaning (resource mutation / schema migration). A read-only
(`ControlSet::User`) session is therefore refused with `not_authorized` before the
repository runs. No new `Permission` enum value is introduced (that would be a
shared command-layer change affecting every transport).

**Console projection `AuditView` (ruling 6).** The handler does **not** serialize
the row verbatim. It emits exactly:

`occurred_at`, `console_user`, `transport`, `action`, `target_type?`,
`target_id?`, `result`, `request_id?`, `fields` (parsed from
`metadata_json.fields`; names only), and `source` as **presence only** - a boolean
`source_present` (true when the row has a `source_ip_hash`), **never** the raw or
truncated HMAC. The full `source_ip_hash` stays server-side; `AdminAuditQuery` has
no source filter, so it never needs to leave the database (T-193). Results are
**newest-first (fixed)**; `limit`/`page_size` is capped at 500 (contract C3);
every string is untrusted text (the SPA renders it as text, subtask 04).

**Audit-of-audit (T-198, ruling 6).** A successful `audit.list` records **one
bounded, values-free** row per session per window: the audit-log route handler
calls `PersistentAuditSink::recordTransportEventBounded` with action
`audit.read`, `result = ok`, `console_user` = the session principal, deduped on a
`(session, window)` key, **no filter values**. This mirrors the identity-read
audit of Task 05.0 and reuses the existing bounded writer. (The command registry
only audits mutating commands, so a `read` command is recorded by the transport,
not the registry.) The sink is reachable from the admin HTTP layer, which already
writes `permission_denied` rows that way.

### REST adapter row

| Method | Admin route | Command |
|---|---|---|
| GET | `/admin/api/v1/audit-log` | `audit.list` |

The adapter maps `page`/`page_size` to `offset`/`limit` (contract C3) and the
flat filter params to the command args; filters use exact grammars (the
timestamps are UTC epoch seconds; `user`/`action`/`result`/`target_type`/
`target_id` are exact-match, byte-capped strings).

## Permission-denied wiring check

The `permission_denied` transport row is written by the Task 01.0 session
middleware; this subtask does not add that call site, but subtask 05 asserts that
a `User`-role session attempting a `manage_users` command (including `audit.list`
itself) produces a `permission_denied` row readable through `audit.list` by an
Admin - a cross-check that the writer and this read side agree on the schema.

## Constraints

- One trail only: `audit.list` reads **exclusively** `admin_audit_log` via
  `IAdminAuditRepository::query`. `auth_audit_log` is unchanged for reads (it
  gains only the retention delete). No second `AuditLogger`, no `audit_log` table.
- The command-layer `AuditRecord`/`IAuditSink` contract is **not** modified; the
  richer admin fields live only in `AdminAuditRecord`/the table.
- `admin_audit_log` and `auth_audit_log` are **out** of the `db.*` allowlist
  (stays `links`, `click_events`, `jobs`); reachable only via `audit.list`.
- No raw IP, secret, or argument value is ever stored or returned; `audit.list`
  never returns a `source_ip_hash` (presence only), and never an update/delete of
  audit rows through any command (retention is time-only, off the command path).
- Attacker-seeded content (T-197, ruling 8): failed-login rows keep the
  attacker-supplied username (capped at 128 bytes + control-stripped at write time
  by Task 01.0 - it is operationally useful); `audit.list` returns it unchanged
  and the SPA renders it as untrusted text and flags unauthenticated-source rows
  (subtask 04). This is not XSS (React escapes text) and not a disclosure (no
  value fields).

## Tests / success criteria

Repository contract tests under `tests/contract/admin/` run against in-memory +
SQLite (+ Postgres where configured); command/integration tests under
`tests/unit/admin/` and `tests/integration/admin/` (prefix `admin__`). See
subtask 05.

- [ ] `audit.list` is paginated and filterable by every documented field,
      newest-first, capped at 500, and requires an **Admin** session
      (`manage_users`); a read-only session is refused.
- [ ] `AuditView` never returns a `source_ip_hash` (presence only), never a
      secret, never an argument value; absent optional fields are omitted.
- [ ] A successful `audit.list` records one bounded `audit.read` row per session
      per window.
- [ ] Login/logout/permission-denied rows and command-audit rows
      (`user.disable`, `link.disable`, `export.*`) are all readable through
      `audit.list`.
- [ ] `deleteOlderThan` on both repositories deletes strictly-older rows in
      bounded batches and reports the count; the contract suite covers it.
- [ ] The retention job with a `ManualClock` deletes beyond the floor, refuses a
      configured `<= 0`/`< 30` window at startup, and emits exactly one summary
      row per trail per pass; a delete failure never blocks requests.
