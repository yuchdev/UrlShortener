# Task 05.0 - Visitor, Fingerprint, and IP Explorer

> Amended 2026-12-03 per the Task 05.0 threat model (T-167..T-185) and owner rulings.

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ⬜ Not started

## Scope

Own the **hash-only identity schema** (`007_admin_identity` migration; ADR
0004 §12) and its repositories (`IVisitorProfileRepository`,
`IFingerprintRepository`, `IIpAddressRepository`, `ITrackingEventRepository`
with in-memory + SQL adapters and shared contract suites), the
`visitor.*`/`fingerprint.*`/`ip.*` **read commands** behind thin route→command
adapters, a tighter identity rate budget, values-free read auditing, a
time-based retention cleanup for the tables this task creates, and the explorer
list/detail pages that render them. This task **defines the schema that task
06.0 writes into** (edge 05.0 → 06.0) and leaves its hashing/permission
contract safe to write into.

**The identity explorer is Admin-only (user ruling).** `visitor.*`,
`fingerprint.*`, and `ip.*` — list, single-record `get`, and every
`related`/traversal read — require an **Admin** session. A read-only
(`ControlSet::User`) session gets `not_authorized` on every identity route and
sees no identity navigation; read-only users keep the aggregate counts already
shown on the dashboard (task 03.0) and per-link pages (task 04.0). Every
response is coarse/masked/hash-only and carries **only opaque per-table
surrogate ids** — the stored HMAC hashes (`visitor_id_hash`,
`fingerprint_hash`, `ip_hash`, `client_id_hash`) never appear in any response,
error, log, audit row, or URL. Raw fingerprint components are never stored or
returned and there is no full-IP surface (`ips:read_full` dropped — ADR 0004
§5, §11; contract C5).

**Depends on:** task 01.0 (loopback admin listener, session/CSRF,
`admin_audit_log` + `PersistentAuditSink`), task 02.0 (route→command adapter,
pagination, error envelope). Risk/distinct fields read `0`/empty until task
06.0 populates `tracking_event`/`fingerprint_signal`.

## Subtasks and execution order

Execute **01 → 02 → 03 → 04 → 05**. Subtask 03 (frontend privacy primitives)
has no backend dependency and may proceed in parallel with 01/02; it is
consumed by 04.

| # | Document | Status | Blocks |
|---|----------|--------|--------|
| 01 | [Backend visitor profiles API](01-backend-visitor-profiles-api.md) | ✅ Complete | 02, 04, 05 |
| 02 | [Backend fingerprints and IPs API](02-backend-fingerprints-and-ips-api.md) | ✅ Complete | 04 |
| 03 | [Frontend privacy primitives](03-frontend-privacy-primitives.md) | ✅ Complete (mocked HTTP; reconciled with the real routes in 05) | 04 |
| 04 | [Frontend explorer pages](04-frontend-explorer-pages.md) | ✅ Complete (mocked HTTP; reconciled with the real routes in 05) | 05 |
| 05 | [Tests](05-tests.md) | ✅ Complete | none |

Subtask 01 builds the schema, the shared infrastructure the other backend
subtask reuses (the `{id}` template-token kind and its validator table, the
identity rate limiter + budget, the values-free read-audit hook, the retention
cleanup) and the `visitor.*` surface. Subtask 02 adds `fingerprint.*`/`ip.*`
against the same schema and infrastructure, no new migration.

## What the frontend can build against while the backend is in progress

The route table and the JSON result shapes are **fixed in subtasks 01-02** and
do not change once the backend lands, so subtasks 03-04 can build and test
against MSW mocks without waiting:

- Routes (all `GET`, admin listener, loopback, Admin-only):
  `/admin/api/v1/visitor-profiles[ /{id} , /{id}/{events|fingerprints|ips} ]`,
  `/admin/api/v1/fingerprints[ /{id} , /{id}/{events|ips|regenerations} ]`,
  `/admin/api/v1/ips[ /{id} , /{id}/{events|fingerprints|visitors} ]`.
- Every identifier in a response and in a URL is the opaque surrogate `id`
  (lowercase hex, 32 chars). No `*_hash` is ever present.
- `VisitorProfileView`, `FingerprintView`, `IpView`, the related-item shapes,
  and the event-item shape are pinned in subtasks 01-02.
- A 403 (`not_authorized`) on any identity route is "not permitted": a
  read-only session hides the identity navigation and renders nothing.

## Key constraints

- Identity data is reached only through typed `visitor.*`/`fingerprint.*`/
  `ip.*` registry commands; the generic `db.rows` browser never reaches the
  identity tables (all six table names are added to `k_forbidden_names`, and no
  identity `ITableSource` is ever registered — ADR 0004 §12). There is **no**
  `VisitorProfilesController`/`FingerprintsController`/`IpAddressesController`/
  DTO/`*Repository` under `src/admin/`.
- Admin-only is enforced by the registry's `Permission`, not the adapter: every
  identity command carries `Permission::write` (the value that means "Admin"),
  `mutating = false`.
- IPs are stored coarse only (IPv4 `/24`, IPv6 `/48`); `ip_hash` is the HMAC of
  the coarse value; responses carry the coarse display form (`ip_coarse`) and
  the surrogate `id`, never `ip_hash`.
- The three identifier hashes use domain-separated HMAC subkeys derived from the
  existing `URL_SHORTENER_ANALYTICS_HASH_SALT` (no new secret); any code
  computing an identity hash refuses the default/empty salt.
- Identity list/get/related share a tighter per-session rate budget
  (`--admin-identity-rate-limit`, default 30) than generic reads, and every
  identity read is audited values-free, bounded to one row per (session,
  command) per window.
- Risk score, risk reasons, smart-signal fields, and distinct counts read
  `0`/empty until task 06.0's `SuspicionAnalyzer`/tracking write populates them;
  this task returns the correct fields/shape with the real stored column, never
  a hardcoded placeholder.
- Masked-out / unavailable fields are **absent** from the JSON, not `null`.
