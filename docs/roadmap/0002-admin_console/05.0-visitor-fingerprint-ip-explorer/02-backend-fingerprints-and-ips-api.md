# 02 - Backend Fingerprints and IPs API

> Amended 2026-12-03 per the Task 05.0 threat model (T-167..T-185) and owner rulings.

**Parent task:** 05.0 Visitor, Fingerprint, and IP Explorer
**State:** ✅ Complete
**Depends on:** subtask 01 (owns the `007_admin_identity` schema, the `{id}` token, the identity rate budget, the read-audit hook)
**Blocks:** 04

## Objective

Ship the fingerprint and IP-address read surface: the `IFingerprintRepository`
and `IIpAddressRepository` ports with in-memory + SQL adapters and shared
contract suites, plus the `fingerprint.*`/`ip.*` registry commands behind the
thin route→command adapter. **Everything is coarse/masked/surrogate-only and
Admin-only.** The `ips:read_full` permission and the full-IP policy branch are
**dropped** (ADR 0004 §5, §11, ruling 3): there is no full-IP surface for any
role, and raw fingerprint components are never stored or returned. No
`FingerprintsController`/`IpAddressesController`/DTOs/`*Repository` under
`src/admin/`.

## Files to add / modify

Ports:

```text
include/url_shortener/storage/i_fingerprint_repository.hpp
include/url_shortener/storage/i_ip_address_repository.hpp
```

Adapters (each `.cpp` in `sources.cmake`):

```text
src/storage/inmemory/in_memory_fingerprint_repository.cpp
src/storage/inmemory/in_memory_ip_address_repository.cpp
src/storage/sql/sql_fingerprint_repository.cpp
src/storage/sql/sql_ip_address_repository.cpp
```

Commands (extend the files subtask 01 created):

```text
src/admin/commands/identity_commands.hpp   # add fingerprint.*/ip.* descriptors
src/admin/commands/identity_commands.cpp
src/admin/commands/admin_command_registration.cpp   # register the new descriptors
src/admin/http/admin_command_endpoints.cpp          # register fingerprints/ips routes (reusing the {id} token + identity rate class)
```

Tables are created by subtask 01's `007_admin_identity` migration; this subtask
adds **no** migration and reuses the `{id}` token, the token→validator table,
the identity rate budget, and the values-free read-audit hook from subtask 01.

## Ports (described; `bool` + `*error`)

`IFingerprintRepository` — read: `List/GetById/ListRelated` for
`events|ips|regenerations`; write (task 06.0): `Upsert`, `AppendSignal`,
`RecordRegeneration`. Maps the `fingerprint`/`fingerprint_signal`/
`fingerprint_regeneration_event` tables. `fingerprint_hash` and `visitor_id_hash`
are HMAC join keys that **stay server-side** and never enter a view.
`IIpAddressRepository` — read: `List/GetById/ListRelated` for
`events|fingerprints|visitors`; write (task 06.0): `Upsert`. Maps `ip_address`
storing only `ip_hash` (HMAC, unique, server-side) + `ip_coarse` (display
network); no column ever holds a full IP.

`ListQuery` carries only paging, a fixed `sort_by` allowlist, `sort_direction`,
and exact-match enumerated filters — **no** free-text `q`, no `LIKE`/prefix/
substring on any column, never a hash filter (T-170). Batched related/distinct
queries bind exactly N placeholders (N = page size, capped 500), built from the
bound count (T-172). `ORDER BY`/`GROUP BY` are fixed literals.

## Fingerprint-signal content contract (ruling 5)

A `fingerprint_signal` row holds **only** a normalized, length-bounded
coarse/summarized attribute, selected from a fixed `signal_name` allowlist; the
writer (task 06.0's `FingerprintNormalizer`) drops any name not on the
allowlist. Allowlist: `browser_family`, `browser_major_version`, `os_family`,
`device_class`, `confidence`, `bot`, `incognito`, `vpn`, `proxy`, `tor`,
`relay`, `datacenter`, `tampering`, `tampering_confidence`, `anomaly_score`,
`anti_detect_browser`, `virtual_machine`, `developer_tools`. **No free-form
component blob** (raw canvas/audio/font/WebGL hash, provider raw JSON, or any
high-cardinality fingerprint component) is ever persisted or returned. `confidence`
and the risk columns live on the `fingerprint` row; everything else above is a
`fingerprint_signal` row.

## New commands (ADR 0004 §6; **`Permission::write` = Admin-only**, `mutating = false`, sync)

| Command | Args | Result (KEYS; coarse/surrogate only) |
|---|---|---|
| `fingerprint.list` | paging, `sort_by`(allowlist), `sort_direction`, `provider?`, `risk_level?` | `{items:[FingerprintView], offset, limit, total}` |
| `fingerprint.get` | `id` | `FingerprintView` + `{signals:[{name,value}], risk_reasons:[]}` |
| `fingerprint.related` | `id`, `relation`(`events`\|`ips`\|`regenerations`, constant per route), paging | `{items:[…], offset, limit, total}` |
| `ip.list` | paging, `sort_by`(allowlist), `sort_direction`, `risk_level?` | `{items:[IpView], offset, limit, total}` |
| `ip.get` | `id` | `IpView` |
| `ip.related` | `id`, `relation`(`events`\|`fingerprints`\|`visitors`, constant per route), paging | `{items:[…], offset, limit, total}` |

`FingerprintView` keys: `id`, `visitor_profile_id`, `provider`, `confidence`,
`first_seen_at`, `last_seen_at`, `redirect_count`, `current_risk_score`,
`current_risk_level`. **No** `fingerprint_hash`, **no** `visitor_id_hash` — the
only identifier in the view is the surrogate `id` (and the surrogate
`visitor_profile_id`). The detail `signals` array holds allowlisted
`{name,value}` pairs (absent when none recorded — not `null`); `risk_reasons` is
empty pre-06.0.

`IpView` keys: `id`, `ip_coarse`, `first_seen_at`, `last_seen_at`,
`redirect_count`, `current_risk_score`, `current_risk_level`. **No** `ip_hash` —
the coarse display network (`ip_coarse`) plus the surrogate `id` are the only
IP-related fields.

Related item shapes: `events` → `{occurred_at, slug, risk_level, referrer}`
(referrer origin-only, control-stripped, text — V-8); `ips` →
`{id, ip_coarse, last_seen_at, current_risk_level}`; `fingerprints` →
`{id, provider, confidence, last_seen_at, current_risk_level}`; `visitors` →
`{id, last_seen_at, redirect_count, current_risk_level}`; `regenerations` →
`{occurred_at}` (surrogate `fingerprint_id` only if needed).

Sort allowlists: fingerprint — `last_seen_at`, `first_seen_at`,
`redirect_count`, `current_risk_score`, `confidence`; ip — `last_seen_at`,
`first_seen_at`, `redirect_count`, `current_risk_score` (both default
`last_seen_at desc`).

`fingerprint.*`/`ip.*` carry `Permission::write` (Admin-only), `mutating =
false`, enforced by the registry; a `ControlSet::User` session is refused
`not_authorized` on every route (audited values-free and bounded, per subtask
01). Each route uses the identity rate budget and the `{id}` token from subtask
01.

Admin routes (ADR 0004 §7, all `GET`, Admin-only):
`/admin/api/v1/fingerprints[ /{id} , /{id}/{events|ips|regenerations} ]` →
`fingerprint.list/.get/.related`;
`/admin/api/v1/ips[ /{id} , /{id}/{events|fingerprints|visitors} ]` →
`ip.list/.get/.related`.

## Requirements

1. List/detail/related are paginated/sorted via task 02.0's shared translation;
   `Permission::write` is enforced by the registry on every descriptor; a
   read-only session is refused `not_authorized` everywhere.
2. **No full-IP branch.** Every role receives the same coarse display network
   (`ip_coarse`) + surrogate `id`; `ip_hash` is **not** returned, and there is no
   `ips:read_full` check anywhere (remove it from the permission model entirely —
   ADR 0004 §5).
3. Masked-out / unavailable fields are **absent** from the JSON (not `null`),
   so their existence is not leaked (ADR 0004 §11; contract C5).
4. Provider-specific raw JSON never reaches a view — only normalized, allowlisted
   `fingerprint_signal` fields appear (contract C1); the normalization boundary
   is task 06.0's `FingerprintNormalizer`.
5. `current_risk_*`, signals, and distinct counts read `0`/empty until task 06.0
   populates them — return the real stored column, never a placeholder (T-180).
6. No `*_hash` (`fingerprint_hash`, `visitor_id_hash`, `ip_hash`) appears in any
   response, error, log, audit row, or URL; a filter supplying a full hash is
   `invalid_request`.
7. In-memory and SQL adapters pass the shared contract suite on in-memory +
   SQLite + Postgres (subtask 05).

## Constraints

- No raw fingerprint components (canvas/audio/font/WebGL) are ever stored or
  returned by any role (ADR 0004 §11; contract C5, C8); `fingerprint_signal`
  rows hold only allowlisted coarse attributes.
- No new migration; the schema is subtask 01's `007_admin_identity`.

## Tests / success criteria

- [ ] `GET /fingerprints` and `GET /ips` are paginated, sortable, filtered by
      enumerated fields only, and return only coarse/surrogate fields — no
      `*_hash` anywhere.
- [ ] Fingerprint detail never includes raw canvas/audio/font/WebGL components;
      `signals` carries only allowlisted names.
- [ ] IP responses are coarse (`ip_coarse` + surrogate `id`) for **every** role;
      there is no `ips:read_full` path, no `ip_hash` in a response, and no full
      IP is ever returned.
- [ ] `Permission::write` is enforced on every descriptor: an Admin succeeds, a
      read-only session gets `not_authorized`; adapters pass the shared contract
      suite on all backends.
