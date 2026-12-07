# 05 - Audit-Write Foundation and First-Admin CLI

> Created 2026-12-02 per ADR 0004 (new subtask).

**Parent task:** 01.0 React Admin Shell and Safe Login Integration
**State:** ✅ Complete
**Depends on:** 02
**Blocks:** 03, 04

## Objective

Lay the audit **write** foundation and the first-admin bootstrap that every
later task depends on, per
[ADR 0004 §4, §8, §12](/docs/adr/0004-admin-console-reconciliation.md) and
[plan.md - Shared contract C7](/docs/roadmap/0002-admin_console/plan.md):

1. the `admin_audit_log` table (SQLite/shared + Postgres migrations);
2. the `IAdminAuditRepository` port with in-memory + SQL adapters;
3. `admin::PersistentAuditSink` (a `commands::IAuditSink`) installed on the
   admin command runtime, so every mutating command is audited with no extra
   call sites;
4. the `admin-create-first-admin` one-shot CLI over the existing
   `FirstAdminBootstrap` (login is impossible without a first admin).

There is **no** third bespoke `AuditLogger` and **no** separate `audit_log`
table: `admin_audit_log` is the one trail, fed by the command audit sink and by
the transport (subtask 02), and read later by `audit.list` (Task 07.0).

## Files to add

Public headers under `include/url_shortener/`, sources under `src/`; every
`.cpp` listed in `sources.cmake` (snake_case, C++17).

```text
include/url_shortener/storage/i_admin_audit_repository.hpp
include/url_shortener/storage/admin_audit_record.hpp
src/storage/inmemory/inmemory_admin_audit_repository.hpp
src/storage/inmemory/inmemory_admin_audit_repository.cpp
src/storage/sql/sql_admin_audit_repository.hpp
src/storage/sql/sql_admin_audit_repository.cpp

include/url_shortener/admin/service/persistent_audit_sink.hpp
src/admin/service/persistent_audit_sink.cpp

include/url_shortener/cli/admin_create_first_admin.hpp
src/cli/admin_create_first_admin.cpp

src/storage/sql/migrations/006_admin_audit_log.sql
db/migrations/postgres/006_admin_audit_log.up.sql
db/migrations/postgres/006_admin_audit_log.down.sql
```

## Files to modify

```text
src/composition/command_runtime.cpp   # install PersistentAuditSink when options.admin present
src/main.cpp                          # dispatch the admin-create-first-admin subcommand (one-shot, before any listener)
src/cli_parser.cpp                    # recognise the admin-create-first-admin subcommand + --username/--password-stdin
sources.cmake                         # list every new .cpp; add ADMIN_CONTRACT_SOURCES if not already present
```

## Data model (`admin_audit_log`, ADR 0004 §12)

Columns: `id`, `occurred_at`, `console_user`, `transport`, `action`,
`target_type`, `target_id`, `source_ip_hash`, `result`, `request_id`,
`metadata_json`. Indexes: `(occurred_at)`, `(console_user)`, `(action)`. The
table is **explicitly OUT** of the `db.tables`/`db.rows` allowlist (which stays
`links`, `click_events`, `jobs`); it holds auth-adjacent data and is reachable
only through the typed `audit.list` command (Task 07.0). Secrets and argument
values never appear in any row (contract C6/C7).

> **Migration numbering (2026-12-02).** Numbers follow execution order: this
> task ships `006_admin_audit_log`; Task 05.0 ships `007_admin_identity`. ADR
> 0004 §12 and the 05.0 specs carry the same numbers, so no gap is ever applied.

## New types and functions

### `admin::AdminAuditRecord`

A value type (not the command-layer `AuditRecord`, which is **not** modified -
every other transport shares it, ADR 0004 §8). Carries the richer admin fields
and maps from a command `AuditRecord`:
`AuditRecord{principal -> console_user, transport, command -> action,
target -> target_id, outcome -> result}`, with null
`source_ip_hash`/`request_id`/`target_type` for command-sourced rows (the
command layer carries none of these and must not carry arg values).

### `IAdminAuditRepository` (port; `bool` + `*error`, ADR 0004 §12)

```cpp
/// Append one audit row. Returns false and writes *error on failure; expected
/// conditions never throw (CLAUDE.md repository convention).
bool append(const AdminAuditRecord& record, std::string* error);

/// Query for audit.list (Task 07.0): filters from/to/user/action/result/
/// target_type/target_id with offset/limit, newest first. Returns false +
/// *error on failure.
bool query(const AdminAuditQuery& query, AdminAuditPage* out, std::string* error);
```

Ship the in-memory adapter (`inmemory_admin_audit_repository`) and the SQL
adapter (`sql_admin_audit_repository`, over SOCI via `SqlDialect`, SQLite +
Postgres). The `query` path is exercised by Task 07.0's `audit.list`, but is
implemented and contract-tested here so the repository is complete.

### `admin::PersistentAuditSink : commands::IAuditSink`

Wraps an `IAdminAuditRepository&`. On each `AuditRecord` the registry emits (one
per mutating command, contract C6/C7), it maps to an `AdminAuditRecord` and
`append`s it. Installed by `build_command_runtime` in place of the default
`LoggerAuditSink` **only when `options.admin` is present** (public runtimes keep
the logger sink). An `append` failure is logged (redacted) but never fails the
command - auditing a mutation must not break the mutation path... except where a
future policy requires fail-closed; for this milestone, best-effort append with
an error log (spec-level decision, smallest choice consistent with the existing
`LoggerAuditSink` being non-fatal).

### `admin-create-first-admin` CLI (over `FirstAdminBootstrap`, ADR 0004 §4)

A **local one-shot** subcommand, never reachable over HTTP:

```text
url_shortener admin-create-first-admin --username <u> --password-stdin
```

- Reads the password from **stdin**, never from argv, never logged.
- Calls `FirstAdminBootstrap::createFirstAdmin(username, password, auditLog)`.
- Exits non-zero printing a generic message on `AdminAlreadyExistsError` (an
  active admin already exists); subsequent accounts are managed by the `user.*`
  commands (Task 07.0).
- Dispatched in `main.cpp` as a one-shot **before** any `io_context`/listener is
  constructed, so it binds no socket (contract C5) and short-circuits like the
  other one-shot subcommands.

## Constraints

- One audit trail only: no `AuditLogger`, no second `audit_log` table
  (ADR 0004 §8). `auth_audit_log` (the `AuthBrokerService`'s internal broker
  log) is unchanged and is **not** read by `audit.list`.
- The command-layer `AuditRecord` contract is **not** modified; the richer
  fields live only in `AdminAuditRecord`/the table.
- No secret (raw token, password, CSRF key, API key) and no argument value ever
  reaches a row or a log (contract C6; CLAUDE.md secret rules). `source_ip_hash`
  is an HMAC of the peer, never the raw IP.

## Tests

Backend, registered in `ADMIN_UNIT_SOURCES` / `ADMIN_INTEGRATION_SOURCES` /
`ADMIN_CONTRACT_SOURCES`, prefix `admin__`:

- `tests/contract/admin/01_admin_audit_repository_contract.cpp` ->
  `admin__01_admin_audit_repository_contract` - the shared repository contract
  suite, run against **both** the in-memory and the SQL (SQLite + Postgres)
  adapters (append then query round-trip; filter correctness; no-secret
  invariant on stored rows).
- `tests/unit/admin/04_persistent_audit_sink_test.cpp` ->
  `admin__04_persistent_audit_sink_test` - a mutating command emits exactly one
  mapped `AdminAuditRecord`; no arg values present; append failure does not
  fail the command.
- `tests/unit/admin/05_first_admin_cli_test.cpp` ->
  `admin__05_first_admin_cli_test` - password read from stdin (not argv);
  success creates one admin; a second invocation fails with the generic
  already-exists error; no password in any output.

## Success criteria

- [ ] `006_admin_audit_log` applies cleanly on SQLite and Postgres; the table
      is out of the `db.*` allowlist.
- [ ] `IAdminAuditRepository` passes the shared contract suite on in-memory +
      SQLite + Postgres.
- [ ] `PersistentAuditSink` is installed on the admin runtime only (via
      `options.admin`); public runtimes keep `LoggerAuditSink`.
- [ ] `admin-create-first-admin --password-stdin` creates the first admin from
      stdin, binds no socket, and fails generically if one already exists.
- [ ] A secret-scan over new code/tests confirms no raw password/token/IP is
      logged or persisted.
