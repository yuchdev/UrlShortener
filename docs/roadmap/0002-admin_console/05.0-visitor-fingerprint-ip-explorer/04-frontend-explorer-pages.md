# 04 - Frontend Explorer Pages

> Amended 2026-12-03 per the Task 05.0 threat model (T-167..T-185) and owner rulings.

**Parent task:** 05.0 Visitor, Fingerprint, and IP Explorer
**State:** ✅ Complete
**Depends on:** 01, 02, 03
**Blocks:** 05

## Objective

Build the list and detail pages for visitor profiles, fingerprints, and IP
addresses, composing `PaginatedTable` (task 02.0) with the privacy primitives
(subtask 03) against the `visitor.*`/`fingerprint.*`/`ip.*`-backed admin
endpoints (subtasks 01-02). The identity explorer is **Admin-only**: its
navigation and routes exist only for Admins; a read-only user never sees them
and a 403 (`not_authorized`) is treated as "not permitted" (ADR 0004 §5, §11).
All IP display is the coarse display network for every role; there is no full-IP
and no hash anywhere (ruling 2, 3).

## Files to add

```text
web/admin/src/api/visitorProfilesApi.ts
web/admin/src/api/fingerprintsApi.ts
web/admin/src/api/ipsApi.ts
web/admin/src/model/visitorProfile.ts
web/admin/src/model/fingerprint.ts
web/admin/src/model/ipAddress.ts
web/admin/src/pages/VisitorProfilesPage.tsx
web/admin/src/pages/VisitorProfileDetailPage.tsx
web/admin/src/pages/FingerprintsPage.tsx
web/admin/src/pages/FingerprintDetailPage.tsx
web/admin/src/pages/IpAddressesPage.tsx
web/admin/src/pages/IpAddressDetailPage.tsx
```

## Endpoints consumed (admin listener, loopback, Admin-only)

```text
GET /admin/api/v1/visitor-profiles[ /{id} , /{id}/{events|fingerprints|ips} ]
GET /admin/api/v1/fingerprints[ /{id} , /{id}/{events|ips|regenerations} ]
GET /admin/api/v1/ips[ /{id} , /{id}/{events|fingerprints|visitors} ]
```

`{id}` is always the opaque surrogate id (lowercase 32-hex). No response carries
a `*_hash` or a full IP.

## Requirements

1. **Admin-only gating.** The three list routes
   (`/admin/visitor-profiles`, `/admin/fingerprints`, `/admin/ips`), the detail
   routes, and the navigation entries are rendered only for an Admin session
   (via `PermissionGate` on the `permissions[]` the admin role holds); a
   read-only session sees no identity navigation and no identity route. The gate
   is a UI hint — the backend enforces. A 403 from any identity endpoint renders
   a "not permitted" state (never a reconstructed or cached value), via the
   shared error envelope (contract C4).
2. Three list pages using `PaginatedTable` with the column sets from subtasks
   01-02 (IP columns show the coarse `ip_coarse` network via `MaskedIp`; the
   surrogate `id` via `SurrogateId`). Sort/filter controls expose only the
   backend's enumerated `sort_by` allowlist and enumerated filters (no free-text
   search over identity fields).
3. Three detail pages at `/admin/visitor-profiles/{id}`,
   `/admin/fingerprints/{id}`, `/admin/ips/{id}`, each with: summary cards, risk
   score + `RiskReasonsList`, related objects (via the `related` sub-routes),
   `IdentityTimeline`, recent events, suspicious events. Risk and distinct fields
   render `0`/empty until task 06.0 populates them (`MetricCard` `notCollected`
   state where the server says tracking is unavailable).
4. `FingerprintDetailPage` additionally renders `FingerprintSignalsPanel`,
   provider + confidence, and regeneration history (`.../regenerations`).
5. `IpAddressDetailPage` additionally renders the `MaskedIp`-wrapped coarse IP,
   associated fingerprints/visitor profiles, and recent events. No full IP and no
   `ip_hash` is ever shown (the backend sends neither).
6. **URLs carry only the opaque surrogate id**, validated client-side against
   the `identityId.ts` grammar (`^[0-9a-f]{32}$`) **before** any request or
   deep-link is built; an invalid id renders "not found", never a store probe.
   No `*_hash` ever appears in a URL (T-181).
7. Query keys: `['visitorProfiles', filters, pagination]`,
   `['fingerprints', filters, pagination]`, `['ips', filters, pagination]`. The
   query cache is **in-memory only** (no `localStorage`/`sessionStorage`
   persistence of identity data) and is cleared on logout. There is **no**
   auto-traversal prefetching of related objects — a related query runs only on
   explicit navigation.
8. Every sensitive field goes through `MaskedIp`/`SurrogateId`/`SensitiveValue`/
   `UntrustedText` — no page renders a raw IP, a hash, or an untrusted string as
   markup.

## Constraints

- No UI affordance may reveal raw fingerprint components, a full IP, or any
  `*_hash`, even behind a client-side toggle (contract C5, C8); the backend never
  sends them, so there is nothing to reveal or reconstruct.
- The frontend never reconstructs masked data and never switches on error codes;
  it renders the shared error envelope (contract C4) and treats 403 as "not
  permitted".

## Verification commands

```bash
cd web/admin && npm run lint && npm run typecheck && npm run test && npm run build
```

## Success criteria

- [ ] Visitor profiles, fingerprints, and IP addresses are paginated and
      filterable (enumerated fields only), Admin-only.
- [ ] A read-only session sees no identity navigation/routes; a forced 403
      renders "not permitted" with nothing cached.
- [ ] Detail pages show related objects and recent events correctly; URLs carry
      only the surrogate id.
- [ ] Every page that shows an IP shows the coarse network only; no hash and no
      full IP appear anywhere in the UI.
- [ ] Raw fingerprint components are not exposed anywhere; logout empties the
      query cache.
