# 03 - Frontend Export and Privacy UI

> Amended 2026-12-05 per rulings D1-D5 (status.md, 2026-12-05): exports are
> inline — the SPA turns the job result's `data` into a client-side Blob download
> (no server file, no `GET` download route); `SettingsPage` renders the
> allowlisted `system.info` privacy fields; `PrivacyNotice` states the accepted
> exact-count re-identification residual (T-231).

**Parent task:** 08.0 Exports, Privacy, and Permissions
**State:** ✅ Complete
**Depends on:** 02
**Blocks:** 04

## Objective

Build the export button/dialog mounted across list/analytics pages, a privacy
notice, and the read-only `SettingsPage` (replacing the task 01.0 placeholder)
backed by `system.info`. React + TypeScript + Vite + TanStack
Router/Query/Table + Tailwind under `web/admin/` (npm, Node 22).

## Files to add

```text
web/admin/src/api/exportsApi.ts
web/admin/src/model/exportJob.ts
web/admin/src/components/admin/ExportButton.tsx
web/admin/src/components/admin/ExportDialog.tsx
web/admin/src/components/privacy/PrivacyNotice.tsx
web/admin/src/pages/SettingsPage.tsx
```

## API binding

`exportsApi.ts` calls the admin-listener endpoints (ADR 0004 §7):

```text
POST /admin/api/v1/exports/analytics        -> export.analytics  (returns {id,state})
POST /admin/api/v1/exports/url-pairs        -> link.export       (returns {id,state})
POST /admin/api/v1/exports/redirect-events  -> export.events     (Admin only; returns {id,state})
GET  /admin/api/v1/exports/{id}             -> poll status + fetch inline data
GET  /admin/api/v1/settings                 -> system.info
```

`exportJob.ts` Zod schema models the result (`id`, `state`,
`rows?`, `data?`) — `data` is the inline payload (CSV text or JSON array), there
is **no** `path` field (D1). All POSTs attach `X-CSRF-Token` via `apiClient`.

## Requirements

1. `ExportButton` + `ExportDialog` are generic: they take an export type
   (`analytics` | `url-pairs` | `redirect-events`) and the current filters, not a
   page-specific payload, so they mount on the URL pairs page (task 04.0), the
   analytics dashboard (task 03.0), and redirect-event tables.
2. `ExportDialog` hides the `redirect-events` (raw) option unless the current
   user holds `write` (derived from `auth.me` `permissions[]`); this is a
   `PermissionGate` UX hint — the backend enforces `permission_for -> write` and
   the D3 result re-check regardless. There is **no** full-IP toggle and **no**
   file-path field (both dropped).
3. `ExportDialog` polls `GET /admin/api/v1/exports/{id}` for job completion
   rather than assuming synchronous completion, then turns the terminal result's
   inline `data` into a client-side Blob download (`text/csv` or
   `application/json`, a fixed safe filename). On a failed job (e.g. the over-cap
   error) it surfaces the backend error message and offers to narrow the
   range/filter; it never presents a partial download (T-233).
4. `PrivacyNotice` surfaces the privacy-policy summary (coarse/masked IP for all
   roles, surrogate ids, hash-only identifiers, no raw fingerprint components)
   **and** the accepted residual that exact counts with no small-cohort
   suppression can, when joined offline across exports, re-identify a small
   cohort (T-231). It mounts on identity-data pages (visitor profiles,
   fingerprints, IPs — task 05.0) and near export controls.
5. `SettingsPage` at `/admin/settings` renders `system.info`'s allowlisted fields
   read-only, including the new `privacy` sub-object — retention windows
   (`identity_retention_days`, `audit_retention_days`), masking status
   (`masking`, `coarse_ip_granularity`), provider mode (`fingerprint_provider`,
   `tracking_enabled`) — **display only**; there is no edit control and no
   `settings.set` call (ADR 0004 §9, contract C6/C8).

## Constraints

- The UI never offers an export type, a full-IP field, or a file-path field the
  backend would refuse; display is always of masked/coarse data the backend
  returned.
- Frontend decoupled from CMake/CTest; verify with `npm run lint`,
  `npm run typecheck`, `npm run test`, `npm run build`.

## Security requirements

This subtask owns these standing requirements (threat model §"Standing
requirements for implementers"):

- **13 [T-231]** — `PrivacyNotice` documents the accepted exact-count
  re-identification residual (no min-cohort floor this milestone).
- **15 [T-233]** (UI half) — a failed/over-cap export surfaces the error and
  offers to narrow the range; never a partial download.

## Success criteria

- [ ] `ExportButton`/`ExportDialog` work from at least the URL pairs page and the
      dashboard, poll for completion, and save the inline result as a Blob.
- [ ] A read-only user never sees the `redirect-events` (raw) export option.
- [ ] `PrivacyNotice` renders on identity-data pages and states the exact-count
      residual.
- [ ] `SettingsPage` shows real retention/masking/provider policy state read-only
      with no edit control.
- [ ] `npm run lint|typecheck|test|build` pass for the added files.
</content>
