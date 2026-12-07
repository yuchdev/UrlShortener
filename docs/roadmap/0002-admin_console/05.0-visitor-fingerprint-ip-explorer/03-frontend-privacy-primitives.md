# 03 - Frontend Privacy Primitives

> Amended 2026-12-03 per the Task 05.0 threat model (T-167..T-185) and owner rulings.

**Parent task:** 05.0 Visitor, Fingerprint, and IP Explorer
**State:** ✅ Complete
**Depends on:** none (parallel with subtasks 01-02; consumed by subtask 04)
**Blocks:** 04

## Objective

Build the reusable presentational masking/display components and
identity-detail widgets (signals panel, risk reasons, timeline) that every
explorer detail page (subtask 04) and later fingerprint-related UI (task
06.0/08.0) composes from. Masking is **entirely server-side** — these components
render exactly what the backend returns and never reconstruct, reveal, or toggle
a full value (ADR 0004 §11; contract C5). The backend sends only coarse display
values and opaque surrogate ids; no `*_hash` and no full IP ever reach the
client (ruling 2).

## Files to add

```text
web/admin/src/components/privacy/MaskedIp.tsx
web/admin/src/components/privacy/SurrogateId.tsx
web/admin/src/components/privacy/SensitiveValue.tsx
web/admin/src/components/analytics/FingerprintSignalsPanel.tsx
web/admin/src/components/analytics/RiskReasonsList.tsx
web/admin/src/components/analytics/IdentityTimeline.tsx
web/admin/src/model/identityId.ts            # the surrogate-id grammar + validator, reused by subtask 04 routes
```

(`SurrogateId` replaces the previously planned `FingerprintId.tsx`: identities
are addressed by the opaque surrogate id, not a hash — ruling 2.)

## Requirements

1. `MaskedIp` renders the backend-provided coarse display network string
   (`ip_coarse`, e.g. `203.0.113.0/24`) only; it has **no** full-IP mode, **no**
   `ip_hash` field, and **no** reveal toggle (the backend never sends a full IP
   or a hash — `ips:read_full` is dropped and hashes stay server-side).
   `SensitiveValue` likewise renders exactly what it receives; neither mask nor
   unmask client-side (contract C5).
2. `SurrogateId` renders an identity's opaque surrogate id (lowercase 32-hex,
   never a hash, never raw components) with a copy-to-clipboard affordance,
   reusing the `PaginatedTable` "copy id" convention from task 02.0. Copy copies
   **only the displayed value**.
3. `identityId.ts` exports the surrogate-id grammar (`^[0-9a-f]{32}$`) and a
   validator; subtask 04 validates every id client-side against it before
   issuing a request and before building a deep-link URL.
4. `FingerprintSignalsPanel` renders the normalized, allowlisted signals
   (`browser_family`, `browser_major_version`, `os_family`, `device_class`,
   `confidence`, `bot`, `incognito`, `vpn`, `proxy`, `tor`, `relay`,
   `datacenter`, `tampering`, `tampering_confidence`, `anomaly_score`,
   `anti_detect_browser`, `virtual_machine`, `developer_tools`) and degrades
   gracefully ("no signals recorded") when fields are **absent** — masked-out
   fields are absent, not `null`, and task 06.0 is what populates them. It never
   renders a raw component.
5. `RiskReasonsList` renders a `risk_reasons[]` array with badges (reuse the
   existing `RiskBadge`); an empty array (pre-06.0) is a normal, non-error state.
6. `IdentityTimeline` renders a mixed chronological feed (fingerprint changes, IP
   changes, redirect/tracking events) for the visitor/fingerprint/IP detail
   pages. Attacker-controlled strings (referrer/user_agent/domain) render as
   **text** through `UntrustedText` — no `dangerouslySetInnerHTML`, no `href`
   built from a referrer (V-8).

## Constraints

- These components do not fetch data; they are presentational and receive typed
  props from subtask 04's pages.
- No UI affordance may reveal raw fingerprint components, a full IP, or any
  `*_hash`, even behind a client-side toggle (contract C5, C8).
- Nothing identity-related is written to `localStorage`/`sessionStorage` or any
  other web storage; copy-to-clipboard copies only the displayed value (T-181).

## Verification commands

```bash
cd web/admin && npm run lint && npm run typecheck && npm run test && npm run build
```

## Success criteria

- [ ] `MaskedIp` renders a coarse value and an absent value correctly (two
      distinct paths; there is no full-value and no hash path).
- [ ] `SurrogateId` renders and copies only the displayed 32-hex id; an invalid
      id prop is handled without rendering a broken link.
- [ ] `FingerprintSignalsPanel` renders a populated allowlisted signals object
      and an empty/absent one without error, and never a raw component.
- [ ] `RiskReasonsList` renders zero, one, and many reasons correctly.
- [ ] `IdentityTimeline` renders a mixed-event fixture in chronological order
      with untrusted strings as text.
