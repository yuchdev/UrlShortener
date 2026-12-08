# 04 - Frontend Public Tracker

> Amended 2026-12-02 per ADR 0004 (superseded design replaced); amended
> 2026-12-04 to pin the no-third-party-SDK / first-party-bundle rule.

**Parent task:** 06.0 Fingerprint Provider and Suspicion Analyzer
**State:** ✅ Complete
**Depends on:** none (integrates against subtask 03's endpoint contract)
**Blocks:** 05

## No third-party network calls (reconciliation)

The milestone makes **no** third-party network call from the server or the
console. ThumbmarkJS is vendored and pinned by exact version + integrity
(lockfile / SRI) and built into the first-party `web/tracker/` bundle — no remote
fingerprinting SDK is loaded at runtime. The production "Fingerprint Pro" path
(see the ["Why Fingerprint Pro"
note](/docs/roadmap/0002-admin_console/status.md)) is **not** built as a live
client this run: it exists only as the server-side `IFingerprintProClient`
fixture seam (subtask 01), off by default. So what *is* built here is the
ThumbmarkJS collector + beacon; what is *not* built is any hosted/vendor SDK or
outbound verification call.

## Deployment status (D3 / G2 — built and tested, NOT deployed this milestone)

`web/tracker/` is **built and tested but not deployed** in Milestone 0002. The
server serves **no** tracker asset (there is no public static route for the
bundle) and **no** public HTML page embeds it. The previous claim that the tracker
is served "under the console's strict CSP" is **removed**: the console is the
loopback admin SPA that anonymous visitors never load, the enhanced-redirect
interstitial is dropped, and a 3xx redirect serves no HTML — so there is no public
host page and no serving origin for the script in this milestone. Identity data
therefore arrives **only** when an operator chooses to embed this bundle on a
first-party page of their own. Such a host page must set the Content-Security-
Policy:

```
default-src 'none'; script-src 'self'; connect-src 'self'
```

(`script-src 'self'` forbids inline and cross-origin script; `connect-src 'self'`
limits the beacon to the first-party tracking endpoint; `default-src 'none'`
denies everything else). The backend is best-effort and does **not** depend on the
tracker running at all (subtask 03), so shipping the bundle build-only this
milestone changes no backend behavior.

## Objective

Build the minimal public, unauthenticated tracker bundle at **`web/tracker/`**
(npm) that runs in the visitor's browser: ThumbmarkJS fingerprint collection
and a `navigator.sendBeacon()` post to the public tracking endpoints. The
**enhanced-redirect interstitial is dropped** — the redirect fast path is
untouched, so there is no `enhancedRedirect.ts` and no collect-before-redirect
glue (ADR 0004 §10, ruling 3). The bundle uses **ThumbmarkJS** only
(FingerprintJS OSS dropped).

## Files to add

```text
web/tracker/package.json
web/tracker/tsconfig.json
web/tracker/vite.config.ts
web/tracker/src/fingerprint_client.ts
web/tracker/src/send_beacon.ts
```

(Replaces the old `web/public-tracker/` tree with its provider-client zoo and
`enhancedRedirect.ts`. If any `web/public-tracker/` scaffolding exists, remove
it rather than maintaining a parallel bundle.)

## Requirements

1. `fingerprint_client.ts` collects a fingerprint via ThumbmarkJS, shapes a
   payload matching subtask 03's `POST /api/v1/tracking/fingerprint` contract
   (provider = `thumbmark`, visitor/fingerprint values, `collected_at`,
   normalized client signals), and sends it. Collection failure must never
   throw out of the public page flow.
2. `send_beacon.ts` posts both the fingerprint payload and the
   `POST /api/v1/tracking/redirect-beacon` payload using
   `navigator.sendBeacon()`, with a `fetch(..., {keepalive:true})` fallback
   when `sendBeacon` is unavailable. Beacon success/failure must never block
   or affect page navigation.
3. The bundle sends **after** navigation has begun (beacon semantics); it does
   **not** delay or gate the redirect in any way (no interstitial, no
   timeout-bound redirect).
4. **Consent / GPC / DNT (D2 / T-214, binding).** Before collecting anything the
   tracker checks the browser's Global Privacy Control / Do-Not-Track signals: if
   `navigator.globalPrivacyControl === true` (equivalent to `Sec-GPC: 1`) **or**
   `navigator.doNotTrack === "1"` (`DNT: 1`), the tracker **collects nothing,
   computes no fingerprint, and sends no beacon** — it is a silent no-op that never
   blocks or gates navigation.
5. **No stable browser-side identifier (D2 / T-214).** The tracker persists **no**
   stable visitor/fingerprint identifier in `localStorage`, `sessionStorage`, or
   cookies; the fingerprint is recomputed per page load, never stored client-side,
   so no fixation/linkability is introduced in the browser.
6. **Server-side GPC/DNT backstop (D2, enforced in subtask 03/06).** A tracking
   POST that carries `Sec-GPC: 1` or `DNT: 1` is accepted with the **normal**
   `202`/`204` response (indistinguishable, no oracle) and then **dropped before
   enqueue** — nothing is queued, normalized, hashed, or persisted. This backstop
   catches non-browser or non-compliant clients; it belongs to the ingest handler
   (subtask 03) and is restated here because the tracker is its first-party
   counterpart.

## Constraints

- The bundle is first-party and imports nothing from `web/admin/` (no auth state,
  no admin API client, no session awareness).
- No collect-before-redirect / interstitial behavior; the backend never
  depends on the tracker running at all (best-effort, subtask 03).
- ThumbmarkJS is pinned by exact version + integrity (lockfile / SRI) and
  vendored; no third-party script is fetched at runtime (T-215 / D3).
- The bundle is build-only this milestone (D3): no server static route, no public
  host page. The CSP a host page must set is `default-src 'none'; script-src
  'self'; connect-src 'self'`.

## Security requirements

Standing requirements from the Task 06.0 threat model that bind this subtask:

- **[13 / T-214 / D2]** Honors `Sec-GPC: 1` / `DNT: 1` (collect nothing, send no
  beacon), persists no stable identifier in browser storage, imports nothing from
  `web/admin/`, never blocks/gates navigation.
- **[14 / T-215 / D3]** ThumbmarkJS vendored + pinned (lockfile/SRI); no runtime
  third-party fetch; built-only (not deployed); documented host-page CSP
  `default-src 'none'; script-src 'self'; connect-src 'self'`.

## Verification commands

```bash
cd web/tracker && npm run lint && npm run typecheck && npm run test && npm run build
```

## Success criteria

- [ ] `fingerprint_client` produces a valid ThumbmarkJS payload matching the
      subtask 03 contract.
- [ ] `send_beacon` uses `navigator.sendBeacon` and falls back to
      `fetch(keepalive)` when it is unavailable.
- [ ] No code path delays or gates navigation on fingerprint collection.
- [ ] The bundle imports nothing from `web/admin/`.
- [ ] With `navigator.globalPrivacyControl` or `navigator.doNotTrack` set, the
      tracker collects nothing and sends no beacon; a storage audit shows no
      persisted identifier (D2 / T-214).
- [ ] ThumbmarkJS is pinned by exact version + integrity; the build produces a
      self-contained bundle with no third-party runtime origin (T-215 / D3).
- [ ] No server route serves the bundle and no public HTML page embeds it this
      milestone; the documented host-page CSP is present in this spec (D3).
