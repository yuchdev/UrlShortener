# 04 - Frontend Audit Log UI

> Amended 2026-12-03 per the Task 07.0 threat model (T-186..T-203) and rulings.

**Parent task:** 07.0 Console Users and Audit Log
**State:** ✅ Complete
**Depends on:** 02
**Blocks:** 05

## Objective

Build `AuditLogPage` and its table over the `audit.list` command, searchable by
every filter the backend supports. One trail only - `admin_audit_log`. The page is
**Admin-only** (ruling 6): `audit.list` requires `manage_users`.

## Files to add

```text
web/admin/src/api/auditLogApi.ts
web/admin/src/model/auditLog.ts
web/admin/src/pages/AuditLogPage.tsx
web/admin/src/components/audit/AuditLogTable.tsx
```

## API binding

`auditLogApi.ts` calls `GET /admin/api/v1/audit-log` (-> `audit.list`). Query
params map to the command args:
`from, to, user, action, result, target_type, target_id, page, page_size` (the
adapter maps `page`/`page_size` to `offset`/`limit`, contract C3).

`auditLog.ts` Zod row schema matches the backend `AuditView` projection (subtask
02): `{ occurred_at, console_user, transport, action, target_type?, target_id?,
result, request_id?, fields?: string[], source_present: boolean }`. There is **no
`source_ip_hash` field** - the backend returns presence only. Fields absent on
command-origin rows (`request_id`, `target_type`) are optional, not null.

## Requirements

1. `AuditLogPage` at `/admin/audit-log`, wrapped in `PermissionGate` on
   `manage_users` (Admin-only); the nav item is hidden for read-only users. The
   server is the authority.
2. `AuditLogTable` built on `PaginatedTable` with columns `Time, Console User,
   Transport, Action, Target Type, Target ID, Result, Source, Fields`. Rows are
   newest-first (server-fixed); server-side paging; **no auto-refresh**.
3. Filter controls for `from, to, user, action, result, target_type, target_id`,
   reflected in URL search params via `useSearchParamsState`; client-side filter
   validation mirrors the backend grammars (epoch-second timestamps; byte-capped
   exact-match strings).
4. Query key `['auditLog', filters, pagination]`.

### Privacy and untrusted-content rendering (T-193/T-197, ruling 6/8/10)

- The `Source` column renders **presence only** (`source_present`): a small
  "present" marker when the row carries a hashed peer, an em-dash when absent
  (command-origin rows). It never shows, reverses, or reconstructs an IP, and the
  raw/truncated `source_ip_hash` is never requested or displayed (audit IPs are
  HMAC-hashed by design; the full value stays server-side).
- Every audit cell renders as **untrusted text** (no HTML interpolation, no
  `dangerouslySetInnerHTML`); `console_user`, `action`, `target_id`, and `fields`
  are treated as attacker-influenceable (failed-login usernames and supplied
  argument names) and are shown with hidden/control characters made visible, as in
  the Task 04.0 untrusted-string rendering.
- Rows from an unauthenticated source (e.g. `login.failure`) are visually flagged
  so a reviewer does not mistake a seeded `console_user` for an authenticated
  actor.
- `fields` renders the names-only array verbatim as text (never a value).

## Constraints

- Frontend decoupled from CMake/CTest; verify with `npm run lint`,
  `npm run typecheck`, `npm run test`, `npm run build`.

## Success criteria

- [ ] Audit log is paginated and searchable by every documented filter; filter
      state is in the URL; newest-first; no auto-refresh.
- [ ] The page/nav is Admin-only (`manage_users`); a read-only user cannot reach
      it (redirect or not-permitted state).
- [ ] The `Source` column shows presence only (marker/em-dash), never an IP or a
      hash; every cell renders as untrusted text; unauthenticated-source rows are
      flagged.
- [ ] Rows from both writers (transport login/denied events and command audits)
      render, with absent optional fields omitted rather than shown as `null`.
