# Task 08.0 - Exports, Privacy, and Permissions

**Parent milestone:** [Milestone 0002 - Admin Console](/docs/roadmap/0002-admin_console/plan.md)
**Status:** ✅ Complete

## Scope

Deliver the single `admin::MaskingService`/`PrivacyPolicy` (the one place masking
lives) and controlled data export as **job commands** reusing the shipped
`JobRunner`/`IAuditSink`. Export is `export.analytics` + `export.events` (new) and
`link.export` (reused); status is `job.get`; raw-event export is Admin-only via a
`permission_for -> write` raise. A read-only Settings view over `system.info`
completes the task. After the hash-only ruling the masking matrix is uniform:
every role sees coarse/masked IP + HMAC `ip_hash`, no full-IP surface. See
[ADR 0004 §5-11](/docs/adr/0004-admin-console-reconciliation.md).

## Subtasks

| # | Document | Status | Blocks |
|---|----------|--------|--------|
| 01 | [Backend privacy and masking](01-backend-privacy-and-masking.md) | ✅ Complete | 02 |
| 02 | [Backend export service](02-backend-export-service.md) | ✅ Complete | 03 |
| 03 | [Frontend export and privacy UI](03-frontend-export-and-privacy-ui.md) | ✅ Complete | 04 |
| 04 | [Tests](04-tests.md) | ✅ Complete | none |

## Depends on

- **Task 01.0** — admin runtime, session/CSRF, and the audit WRITE foundation
  (`PersistentAuditSink` over `commands::IAuditSink`), which audits every
  `export.*` job automatically.
- **Task 02.0** — route->command adapter, pagination (C3), error envelope (C4).
- **Task 05.0** — identity repositories and `ip.*`/`fingerprint.*`/`visitor.*`
  handlers, whose sensitive fields are routed through `MaskingService`.
- **Tasks 03.0/04.0** — the analytics reads (`GetAggregateStats`,
  `IAdminAnalyticsRepository`) reused by `export.analytics`/`export.events`.

## Key constraints

See the Task 08.0 threat model
(`docs/security/0002-08.0-exports-privacy-permissions-threat-model.md`,
T-219..T-233, 17 standing requirements) and rulings D1-D5 (status.md,
2026-12-05).

- No `src/admin/controllers/*`, no `ExportController`/`ExportService`/`ExportDto`
  stack, no `UrlPairsAdminRepository`; behaviour is descriptors + `ExportPolicy` +
  `export_formatter` + reused services + the thin adapter (ADR 0004 §6-7).
- Exports apply the **exact same** `MaskingService`/projection as the live API —
  never a separate export-only masking path; `export.events` uses the
  `analytics.link_events` projection and omits `client_id_hash`/`*_hash` for all
  roles ([plan.md — contract C5](/docs/roadmap/0002-admin_console/plan.md)).
- **D1** — exports deliver **inline only** over the admin transport (the admin
  runtime has no `allow_paths`); no server file, no `GET` download route; the SPA
  saves the inline result as a Blob.
- Raw-event export is Admin-only (`permission_for -> write`) and still masked;
  read-only may export aggregate analytics only. **D3** — result retrieval
  re-checks the creating permission and owner session, so a read-only user cannot
  fetch a raw-event export and one session cannot fetch another's.
- **D2** — a slug-less `export.events` dump is allowed under a row cap + the
  366-day range cap, with no per-visitor key in any row.
- **D4** — the export submit, completion, failure and result retrieval each write
  a values-free `admin_audit_log` row (through the sink), argument names only
  ([plan.md — contract C7](/docs/roadmap/0002-admin_console/plan.md)).
- `POST /exports/*` count against the per-session **mutation** rate budget; all
  jobs serialize on the one process-wide `JobRunner` (`busy` when the queue is
  full).
- Settings is **read-only** over `system.info`, extended (**D5**) with an
  allowlisted non-secret privacy field set (retention, masking, provider,
  tracking flag); no `settings.set`, no `settings:write`, no secret (ADR 0004
  §9).
