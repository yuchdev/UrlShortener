# 01 - Backend Visitor Profiles API and Identity Foundation

> Amended 2026-12-03 per the Task 05.0 threat model (T-167..T-185) and owner rulings.

**Parent task:** 05.0 Visitor, Fingerprint, and IP Explorer
**State:** ✅ Complete
**Depends on:** task 01.0 (admin listener, `admin_audit_log`, `PersistentAuditSink`), task 02.0 (adapter/pagination/error envelope)
**Blocks:** 02, 04, 05, and (schema) task 06.0

## Objective

Own and ship the **hash-only identity schema** (ADR 0004 §12) plus the shared
identity infrastructure the whole task reuses, and the visitor-profile
read surface:

- the `007_admin_identity` migration (both SQL dialects + the SQLite bootstrap
  path) that **task 06.0 writes into**;
- the `IVisitorProfileRepository` and `ITrackingEventRepository` ports with
  in-memory + SQL adapters and shared contract suites;
- the `visitor.*` registry commands behind thin route→command adapters;
- the declarative `{id}` template-token kind + its token-kind→validator table
  (reused by subtask 02 and by task 07.0's `{username}`);
- the identity key-derivation contract (domain-separated HMAC subkeys);
- the per-session **identity rate budget**, the **values-free read-audit** hook,
  and the **time-based retention cleanup** for the tables this task creates.

There is **no** `VisitorProfilesController`, **no** `VisitorProfileDto`, and
**no** `VisitorProfilesRepository` under `src/admin/`: identity data is reached
only through typed, masked commands.

## Files to add / modify

Ports (public headers):

```text
include/url_shortener/storage/i_visitor_profile_repository.hpp
include/url_shortener/storage/i_tracking_event_repository.hpp
```

Adapters (each `.cpp` listed in `sources.cmake`):

```text
src/storage/inmemory/in_memory_visitor_profile_repository.cpp
src/storage/inmemory/in_memory_tracking_event_repository.cpp
src/storage/sql/sql_visitor_profile_repository.cpp
src/storage/sql/sql_tracking_event_repository.cpp
src/storage/sql/sql_identity_schema.cpp          # single idempotent 007 bootstrapper (owner of the DDL)
```

Identity hashing contract (public header; implemented over `ClientIdHasher`):

```text
include/url_shortener/analytics/identity_hasher.hpp
src/analytics/identity_hasher.cpp
```

Migrations — **this subtask owns `007_admin_identity`**, the full identity +
tracking schema (ADR 0004 §12). Next free numbers after `006_admin_audit_log`
(SQLite/shared) and the Postgres `006_*`:

```text
src/storage/sql/migrations/007_admin_identity.sql           # normative reference, synced with SqlIdentitySchema::Bootstrap
db/migrations/postgres/007_admin_identity.up.sql
db/migrations/postgres/007_admin_identity.down.sql
```

Adapter extension (the `{id}` token + identity rate budget + read-audit hook):

```text
include/url_shortener/admin/http/admin_list_route.hpp        # add the {id} token constant; AdminListRoute/AdminObjectRoute identity flags
include/url_shortener/admin/http/admin_command_endpoints.hpp # identity limiter + audit-sink dependency
src/admin/http/admin_command_endpoints.cpp                   # decodeIdSegment + token->validator table; identity rate class; read audit
```

Commands + registration + routes:

```text
src/admin/commands/identity_commands.hpp        # visitor.* here; fingerprint.*/ip.* added by subtask 02
src/admin/commands/identity_commands.cpp
src/admin/commands/admin_command_registration.cpp   # register visitor.* descriptors
```

Retention + config:

```text
include/url_shortener/admin/service/identity_retention_job.hpp
src/admin/service/identity_retention_job.cpp
include/url_shortener/core/config.hpp + src/cli_parser.cpp   # AdminConfig identity flags
src/app/table_catalog.cpp                                    # add the six identity table names to k_forbidden_names
```

Defense-in-depth: add `visitor_profile`, `fingerprint`, `fingerprint_signal`,
`fingerprint_regeneration_event`, `ip_address`, `tracking_event` to
`k_forbidden_names` (now 12 names), and assert no identity `ITableSource` is
ever constructed/registered.

## Migration `007_admin_identity` — schema (hash-only; ADR 0004 §12)

Create all six tables (the `fingerprint`/`ip_address` adapters land in subtask
02, but the schema is one migration created here so task 06.0 can write every
table). `admin_audit_log` is **not** here — it is `006_admin_audit_log`, owned
by task 01.0.

| Table | Columns (one line) |
|---|---|
| `visitor_profile` | `id`, `primary_fingerprint_id`, `first_seen_at`, `last_seen_at`, `redirect_count`, `known_fingerprint_count`, `known_ip_count`, `regeneration_attempt_count`, `current_risk_score`, `current_risk_level` |
| `fingerprint` | `id`, `visitor_profile_id`, `provider`, `fingerprint_hash` (HMAC, unique), `visitor_id_hash` (HMAC), `confidence`, `first_seen_at`, `last_seen_at`, `redirect_count`, `current_risk_score`, `current_risk_level` |
| `fingerprint_signal` | `id`, `fingerprint_id`, `signal_name` (allowlisted), `signal_value_bounded`, `created_at` |
| `fingerprint_regeneration_event` | `id`, `visitor_profile_id`, `fingerprint_id`, `occurred_at` |
| `ip_address` | `id`, `ip_hash` (HMAC, unique), `ip_coarse` (display network), `first_seen_at`, `last_seen_at`, `redirect_count`, `current_risk_score`, `current_risk_level` |
| `tracking_event` | `id`, `slug`, `link_id`, `visitor_profile_id`, `fingerprint_id`, `ip_id`, `risk_score`, `risk_level`, `referrer_bounded`, `occurred_at` |

Indexes exactly as ADR 0004 §12. `id` is `TEXT` and holds an opaque surrogate
(see "Surrogate id grammar"); the `*_hash` columns are the HMAC join keys and
**never leave the server**. `current_risk_*` / `*_count` / `signal_value_bounded`
are written only by task 06.0's tracking pipeline and are never settable through
any command argument (T-180).

Migration rules (T-175): all DDL is idempotent (`CREATE TABLE/INDEX IF NOT
EXISTS`); applied atomically (one transaction per dialect — rollback on partial
failure); versioned. **SQLite has no file-based runner**, so the whole 007 DDL
is applied by one owner, `SqlIdentitySchema::Bootstrap`, invoked once at admin
runtime composition before any identity repository serves traffic (the four
repositories do **not** each bootstrap). The `007_admin_identity.sql` file is the
normative reference copy and must stay in sync with that `Bootstrap`, mirroring
`SqlAdminAuditRepository::Bootstrap` / `006_admin_audit_log.sql`. Postgres uses
`PostgresMigrationRunner` with `.up.sql`/`.down.sql`; `.down.sql` cleanly drops
all six tables. Any newly created SQLite database file is `0600`, consistent
with the admin auth store. All predicates are bound parameters; `ORDER BY` /
`GROUP BY` are fixed literals (T-170/T-172).

## Surrogate id grammar and the `{id}` template token

- **Surrogate id (`id` column, response `id`/`*_id` fields, URL `{id}`).**
  Opaque, **not** derived from any hash: lowercase hex, exactly 32 characters
  (128 random bits), grammar `^[0-9a-f]{32}$`. Generated at row insert by task
  06.0's writer (or by the repository's `Upsert`). It is the **only**
  cross-reference identifier in any response and the only value accepted as an
  `id` filter/path value (T-168). A client-supplied full hash as any filter is
  `invalid_request` (T-170).
- **`{id}` route token.** Add a `k_admin_id_token` constant (value `{id}`)
  alongside the existing `k_admin_slug_token`. Generalize the template matcher
  into a **token-kind → validator** table: a template segment equal to a known
  token is captured, percent-decoded **exactly once**, and rejected
  (`400 invalid_request`, before any command/store access) when it contains `/`,
  `\`, `%` (surviving/encoded separator), NUL, a control byte, is a `.`/`..`
  dot-segment, is empty, or is over-length — then the token's validator runs
  (`isValidSlug` for `{slug}`; a new `isValidIdentityId` enforcing the 32-hex
  grammar for `{id}`). Expose `decodeIdSegment(std::string_view raw,
  std::string* out)` mirroring the existing `decodeSlugSegment`. Exact routes win
  over templates; one captured token per template; literal segments may follow
  it. The table is designed so task 07.0 adds a `k_admin_username_token` constant
  (value `{username}`) + a username validator with no matcher change.
- **Relations are fixed literal sub-paths**, never captured variables: one
  declared route per relation (`/{id}/events`, `/{id}/fingerprints`,
  `/{id}/ips`, …), each wiring the `relation` command arg as a **constant** in
  its descriptor. An unknown relation segment matches no route → router terminal
  `404`. GET-only; a wrong method on a known shape is `405` + `Allow`.

## Identity key derivation (domain-separated; no new secret; T-169 / ruling 4)

`identity_hasher.hpp` derives three **domain-separated** subkeys from the
existing analytics hash salt (`URL_SHORTENER_ANALYTICS_HASH_SALT`; no new env
var to configure). Each per-kind subkey is an HMAC of a fixed label under the
analytics hash salt, and the stored identity hash is then an HMAC of the value
under that subkey:

| Kind | Subkey label | Stored hash is... |
|---|---|---|
| visitor | `urlshortener/identity/visitor/v1` | `HMAC(subkey, provider_visitor_id)` → `visitor_id_hash` |
| fingerprint | `urlshortener/identity/fingerprint/v1` | `HMAC(subkey, normalized_fingerprint_value)` → `fingerprint_hash` |
| ip | `urlshortener/identity/ip/v1` | `HMAC(subkey, ip_coarse)` → `ip_hash` |

Domain separation guarantees a `fingerprint_hash` can never equal or correlate
with an `ip_hash`, and the identity subkeys never equal the click-events
`client_id_hash` key. `ip_hash` is taken over the **coarse** value, so a salt
leak reveals at most the `/24` or `/48`, never the host. **The default/empty
salt is refused wherever an identity hash is computed** — admin mode already
refuses it; task 06.0's public tracking writer must also refuse to enable
(record that as a cross-task requirement). Rotating the salt starts a new hash
generation: existing identity rows are orphaned and age out by retention; there
is **no re-keying** in this milestone (documented limitation). The salt and the
derived subkeys are never logged, serialized into any view/export, or placed in
`system.info` (treat under `redactSecretValue`; V-4).

## IP coarsening (ruling 3)

Task 06.0's writer coarsens before hashing; this subtask pins the contract the
stored data obeys: IPv4 → `/24` (last octet zeroed, e.g. `203.0.113.0/24`);
IPv6 → `/48`. An IPv4-mapped IPv6 address (`::ffff:a.b.c.d`) is unwrapped to its
IPv4 form and coarsened to `/24`. Loopback and private/link-local ranges are
coarsened by the same rule with **no** special-casing or exemption (they yield a
coarse network like any other and are never exempt from hashing). `ip_coarse` is
the display form shown to Admins; **no raw address is stored anywhere**.

## Ports (described, not implemented; `bool` + `*error`, `IClock` injected)

`IVisitorProfileRepository` — read: `List(ListQuery, *out, *error)` (paging/
sort/enumerated filters, returns items + total), `GetById(id, *out, *error)`,
`ListRelated(id, relation, Page, *out, *error)` for `events|fingerprints|ips`;
write (used by task 06.0): `Upsert(VisitorProfileRecord, *error)`,
`BumpCounters(...)`. `ITrackingEventRepository` — write: `Insert(TrackingEvent,
*error)` (from the tracking handler, task 06.0); read: distinct-count and
related-row queries that back `visitor.related`, the `isTrackingAvailable`
existence probe, and `analytics.link*`. Records are hash-only (no raw IP, no raw
fingerprint components). `ListQuery` carries only paging, a fixed `sort_by`
allowlist, `sort_direction`, and exact-match enumerated filters (no free-text
`q`, no hash/prefix match — T-170). Batched related/distinct queries bind
exactly N placeholders (N = page size, capped 500), built from the bound count,
never from text (T-172).

This subtask also makes `IAdminAnalyticsRepository::isTrackingAvailable` real:
`available = (tracking feature enabled) AND (>=1 tracking_event row exists)` via
a cheap indexed `EXISTS` probe (not `COUNT(*)`, not mere schema presence). It
stays `false` with the schema present but no rows, `true` after the first insert
(T-173). `perSlugCounts`, the overview identity totals, and the suspicious
series become real where data exists (in-memory + SQL), still zero when no
tracking rows exist.

## New commands (ADR 0004 §6; **`Permission::write` = Admin-only**, `mutating = false`, sync)

| Command | Args | Result (KEYS) |
|---|---|---|
| `visitor.list` | paging, `sort_by`(allowlist), `sort_direction`, `risk_level?` | `{items:[VisitorProfileView], offset, limit, total}` |
| `visitor.get` | `id` | `VisitorProfileView` + `{related:{fingerprints_total, ips_total, events_total}}` |
| `visitor.related` | `id`, `relation`(`events`\|`fingerprints`\|`ips`, constant per route), paging | `{items:[…], offset, limit, total}` |

`VisitorProfileView` keys: `id`, `primary_fingerprint_id`, `first_seen_at`,
`last_seen_at`, `redirect_count`, `known_fingerprint_count`, `known_ip_count`,
`regeneration_attempt_count`, `current_risk_score`, `current_risk_level`. All
ids are surrogates; **no hash field**. Related item shapes: `fingerprints` →
`{id, provider, confidence, last_seen_at, current_risk_level}`; `ips` →
`{id, ip_coarse, last_seen_at, current_risk_level}`; `events` →
`{occurred_at, slug, risk_level, referrer}` (referrer origin-only via
`ReduceReferrer`, control-stripped, rendered as text — V-8).

`visitor.*` carry `Permission::write` (the registry value that means "Admin";
precedent: `exports:create_raw`, a non-mutating `read` command whose
`permission_for` raises to `write`). A uniform base `write` is used here rather
than a `permission_for` hook because **every** argument value requires Admin. A
`ControlSet::User` session is refused with `not_authorized` by
`AccessGuard::requireWrite` inside `CommandRegistry::execute`; the transport adds
no permission layer. Sort allowlist: `last_seen_at`, `first_seen_at`,
`redirect_count`, `current_risk_score` (default `last_seen_at desc`).

Admin routes (ADR 0004 §7, all `GET`, Admin-only): `/admin/api/v1/visitor-profiles`
→ `visitor.list`; `.../{id}` → `visitor.get`;
`.../{id}/{events|fingerprints|ips}` → `visitor.related`.

## Identity rate budget (T-178) and values-free read auditing (T-174)

- **Identity rate budget.** Identity list/get/related routes use a **separate,
  smaller** per-session budget than generic reads — new flags
  `--admin-identity-rate-limit` (default `30`; `0` disables) and
  `--admin-identity-rate-window-seconds` (default `60`) on `AdminConfig`,
  following the `--admin-list-*` / `--admin-mutation-*` naming. Add a third owned
  limiter (`identity_limiter_`) to `AdminCommandEndpoints`, keyed on the
  **session id** (never the shared loopback peer). A route declares it belongs to
  the identity rate class via a flag on its descriptor. Over budget →
  `429 rate_limited` + `Retry-After`, no command run.
- **Values-free read audit.** On every identity command invocation (list, get,
  related), on **both** success and `not_authorized`, write at most one
  `admin_audit_log` row per `(session, command)` per window via
  `PersistentAuditSink::recordTransportEventBounded`, dedup key
  `identity_read:<session_id>:<action>`, window =
  `--admin-identity-rate-window-seconds`. Row fields: `console_user` (session
  principal), `transport = "admin"`, `action` = command name
  (`visitor.list`/`visitor.get`/`visitor.related`), `target_type` ∈
  `{visitor,fingerprint,ip}`, `target_id` = the surrogate `id` for get/related
  (empty for list), `result`, `source_ip_hash` (HMAC of the peer), `request_id`.
  **Never** a hash value, a filter value, or any result body. This requires
  threading a `PersistentAuditSink&` + peer-hash into `AdminCommandEndpoints`
  (see "Design decisions for the coder"); only identity routes (flagged) emit a
  read-audit row, so generic reads are unaffected.

## Retention cleanup (T-179; this task owns it)

Add `IdentityRetentionJob` (reusing the `RetentionCleanupJob` pattern) that
deletes `tracking_event`, `fingerprint_signal`, and
`fingerprint_regeneration_event` rows older than a configured window; identity
summaries (`visitor_profile`/`fingerprint`/`ip_address`) are retained while
referenced. New flag `--admin-identity-retention-days` (default `90`, floor
`7`): a value below the floor, or any value that would "delete everything", is
refused at startup. The job uses the injected clock, runs in bounded batches,
never blocks a request, and writes **one** values-free summary audit row per
pass (counts only). **No per-subject purge command ships this milestone** —
retention expiry is the erasure mechanism (documented limitation); a future
purge-by-hash would be Admin-only, audited, and values-free.

## Design decisions for the coder (beyond the as-built adapter)

These extend code the admin adapter does not yet carry; implement as part of
this subtask:

1. `AdminCommandEndpoints` gains a third limiter + the two identity flags, a
   per-route "identity rate class" flag, and a borrowed `PersistentAuditSink&` +
   peer-`source_ip_hash` hasher for the read-audit hook. Its constructor
   signature changes; update task 01.0/02.0/04.0 call sites in the admin runtime
   composition accordingly (same process, admin thread only).
2. The `{id}` token + `isValidIdentityId` + token-kind→validator table live in
   the adapter (subtask 01); subtask 02 and task 07.0 reuse them unchanged.

## Requirements

1. List is paginated/sorted via task 02.0's shared translation (`page/page_size`
   → `offset/limit` capped at 500; `sort_by`/`sort_direction` validated against
   the per-command allowlist, bad value → `invalid_request`);
   `PageResponse.total` = command `total`. Only enumerated exact-match filters
   are accepted — **no** free-text `q`, no `LIKE`/prefix on any column, never a
   hash filter (T-170).
2. `current_risk_score`/`current_risk_level`, distinct counts, and
   `isTrackingAvailable` return the **real stored column/probe** (`0`/`low`/
   `false` until task 06.0 populates them), never a hardcoded placeholder.
3. Every `visitor.*` command carries `Permission::write`; a `ControlSet::User`
   session is refused `not_authorized` on every visitor route (enforced by the
   registry, not the adapter), and that refusal is audited values-free and
   bounded.
4. Responses carry only the opaque surrogate `id`; `visitor_id_hash` and any
   other `*_hash` never appear in any response, error, log, audit row, or URL.
5. In-memory and SQL adapters pass the **same** shared contract suite
   (`tests/contract/admin/`), run against in-memory + SQLite + Postgres
   (subtask 05).
6. No raw fingerprint components are ever stored or returned by this surface;
   masked-out/unavailable fields are **absent** from JSON, not `null`.

## Constraints

- All identity access is through the typed `visitor.*` commands; the six
  identity tables are in `k_forbidden_names` and no identity `ITableSource` is
  registered, so `db.rows` can never reach them (`db.*` allowlist stays
  `links`/`click_events`/`jobs`).
- Masking is server-side and the stored schema is already coarse/hash-only, so
  the view serializes stored columns directly (minus the `*_hash` columns);
  task 08.0's `admin::MaskingService` later owns field formatting without
  changing the public shape (ADR 0004 §11).

## Tests / success criteria

- [ ] `007_admin_identity` applies cleanly and **idempotently** on SQLite
      (via `SqlIdentitySchema::Bootstrap`) and Postgres (via
      `PostgresMigrationRunner`), creates all six tables with the ADR §12
      indexes, rolls back on a forced mid-migration failure, and a newly created
      SQLite file is `0600`.
- [ ] `IVisitorProfileRepository` + `ITrackingEventRepository` in-memory and SQL
      adapters pass the shared contract suite on all backends.
- [ ] `visitor.list/get/related` return the documented shapes, paginated, with
      enumerated filters only, risk/distinct fields reading `0` on an empty
      tracking table and correct values once populated.
- [ ] `Permission::write` is enforced: an Admin session succeeds, a read-only
      session gets `not_authorized` on every visitor route, and both outcomes
      produce exactly one bounded, values-free audit row per window.
- [ ] No `*_hash` appears in any `visitor.*` response; `{id}` hostile inputs
      (`..`, `a/b`, `a%2fb`, `a%00`, wrong charset, over-length) each yield
      `invalid_request` with no command run; an unknown relation is `404`.
- [ ] `isTrackingAvailable` is `false` with schema present / no rows and `true`
      after one insert, via an `EXISTS` probe (not a full scan).
- [ ] `IdentityRetentionJob` deletes `tracking_event`/`fingerprint_signal`/
      `fingerprint_regeneration_event` older than the window on both SQL
      backends, retains referenced summaries, respects the floor, and writes one
      summary audit row per pass.
