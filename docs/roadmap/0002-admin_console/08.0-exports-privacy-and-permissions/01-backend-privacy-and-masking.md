# 01 - Backend Privacy and Masking

> Amended 2026-12-05 per the Task 08.0 threat model
> (`docs/security/0002-08.0-exports-privacy-permissions-threat-model.md`,
> T-221/T-222) and rulings D1-D5 (status.md, 2026-12-05). The masking matrix is
> uniform (every role sees coarse/masked IP + surrogate ids; no full-IP branch,
> no `ips:read_full`); `MaskingService` is made the structural single path for
> both the live identity reads **and** the redirect-event export projection.

**Parent task:** 08.0 Exports, Privacy, and Permissions
**State:** ✅ Complete
**Depends on:** task 01.0 (admin runtime), task 05.0 (identity repositories +
`ip.*`/`fingerprint.*`/`visitor.*` command handlers that call into masking),
task 04.0 (`analytics.link_events` redirect-event projection)
**Blocks:** 02

## Objective

Implement the centralized `admin::PrivacyPolicy` and `admin::MaskingService` —
the single place field suppression, IP coarsening and fingerprint stripping live
— and route every admin surface that serializes a sensitive field through them:
the task 05.0 `ip.*`/`fingerprint.*`/`visitor.*` handlers, the task 04.0
`analytics.link_events` redirect-event projection, and (subtask 02) the
`export.events` redirect-event export. After the hash-only ruling (ADR 0004 §11)
the matrix is uniform: **every role** (Admin and read-only) sees only
coarse/masked IP values plus the opaque per-table surrogate `id`; the stored
HMAC join keys (`visitor_id_hash`, `fingerprint_hash`, `ip_hash`,
`client_id_hash`) never leave the process.

## Files to add / modify

```text
include/url_shortener/admin/service/privacy_policy.hpp     # add
src/admin/service/privacy_policy.cpp                       # add
include/url_shortener/admin/service/masking_service.hpp    # add
src/admin/service/masking_service.cpp                      # add
src/admin/commands/identity_commands.cpp                   # modify (task 05.0): route ip_coarse/surrogate/suppression through MaskingService
src/admin/commands/analytics_commands.cpp                  # modify (task 04.0): route the analytics.link_events projection through the shared event field-set
```

Every new `.cpp` is appended to the admin service source list in `sources.cmake`
(the `ADMIN_*` lists). There is **no** `src/admin/privacy/` directory and no
`PrivacyPolicy`/`MaskingService` config duplication.

## New types and functions

### `admin::MaskingService` (the structural single masking point)

Stateless field transformers plus the one event-row field-set, called by every
identity handler, the `analytics.link_events` projection, and the `export.events`
serializer before serialization. No `currentUser`/role branch (masking is
role-independent):

```cpp
/// The one place field suppression, IP coarsening, fingerprint stripping and
/// redirect-event projection live (ADR 0004 §11; T-221/T-222). Every admin
/// surface that emits identity or redirect-event data routes the field through
/// here before serialization; the output never contains a full IP, a raw
/// fingerprint component, or any *_hash (including client_id_hash).
class MaskingService
{
public:
    explicit MaskingService(const PrivacyPolicy& policy);

    /// Returns the coarse display network for a value already coarsened at
    /// ingest (IPv4 /24, IPv6 /48); never a full address and never ip_hash.
    std::string maskIp(const std::string& coarse) const;

    /// Drops any raw fingerprint component (canvas/audio/font/WebGL). Such
    /// fields are never stored, so this is a defensive strip over a normalized
    /// envelope.
    void stripRawFingerprintComponents(FingerprintSignals& signals) const;

    /// True when an identity field must be OMITTED from the output entirely
    /// (absent, not null) — the serializer skips the key rather than write null.
    bool isSuppressed(IdentityField field) const;

    /// The allowlisted column name set for a serialized redirect-event row,
    /// shared by analytics.link_events (live) and export.events (export):
    /// {event_id, occurred_at, status_code, domain, referrer, user_agent}.
    /// client_id_hash and every *_hash are ABSENT from the set, so no serializer
    /// that consumes it can project a hash (C5 single-path, T-220/T-222).
    const std::vector<std::string>& clickEventColumns() const;
};
```

### `admin::PrivacyPolicy` (config-backed, non-secret inputs)

Holds the configurable privacy inputs read from `ServerConfig::admin` and the
fingerprint flags (ADR 0004 §10, §12) — no `fingerprinting:` YAML block, no
`store_raw_debug_payloads` flag (raw components are never stored):

```cpp
/// Configurable, non-secret privacy inputs for MaskingService and the Settings
/// view (subtask 02 D5). Sourced from ServerConfig/CLI/env; carries no secret
/// (never the analytics salt, the Fingerprint Pro API key, a DSN or a key path).
class PrivacyPolicy
{
public:
    struct Config
    {
        std::uint32_t identity_retention_days = 90;  // --admin-identity-retention-days
        std::uint32_t audit_retention_days = 365;     // --admin-audit-retention-days
        std::string coarse_ip_granularity = "ipv4_24_ipv6_48";  // fixed label
        std::string fingerprint_provider = "noop";    // noop|thumbmark|fingerprint_pro
        bool tracking_enabled = false;                 // --fingerprint-tracking-enabled
    };
    explicit PrivacyPolicy(Config config);
    const Config& config() const;  // read by MaskingService, Settings view, retention job
};
```

## Requirements

1. **Masking is uniform across roles.** Coarse/masked IP (`ip_coarse`) +
   surrogate `id` for every role; no `admin + ips:read_full -> full IP` branch
   (that permission is dropped, ADR 0004 §5). Raw fingerprint components are
   never stored and never returned.
2. **Masked-out fields are absent** from the output (JSON and, in subtask 02,
   CSV) — not `null`, not an empty-with-key — so their existence is not leaked
   (contract C5; matches task 05.0's constraint; standing requirement 17).
3. **`MaskingService` owns these fields and no handler re-implements them**
   (T-221/T-222, standing requirement 4): (a) IP display coarsening (`maskIp`);
   (b) fingerprint raw-component stripping (`stripRawFingerprintComponents`);
   (c) identity-field suppression (`isSuppressed`); (d) the redirect-event column
   set (`clickEventColumns`) that omits `client_id_hash`/`*_hash`. The task 05.0
   `ip.*`/`fingerprint.*`/`visitor.*` handlers and the task 04.0
   `analytics.link_events` projection are rewired to consult these; no handler
   keeps a second masking branch.
4. **Live API and exports call the same functions** (contract C5, structural
   single path). `export.events` (subtask 02) serializes a redirect-event row
   **only** through `clickEventColumns` + the shared row serializer that
   `analytics.link_events` uses; `export.analytics` reuses the same aggregate
   serializer as `analytics.overview`. No bespoke export row builder re-projects
   a raw row.
5. **The refactor is strictly behaviour-preserving** (T-221, standing
   requirement 3). Every shipped task 05.0 identity-response test and task 04.0
   `analytics.link_events` test stays green **unchanged**, and a characterization
   test (subtask 04) pins the output byte-identical before/after the rewire.
6. Retention windows, coarse-IP granularity, provider name and the
   tracking-enabled flag are non-secret inputs to `PrivacyPolicy` sourced from
   `ServerConfig` (reuse the existing config plumbing; no app-level YAML block).
   They feed both `MaskingService` and the Settings view (subtask 02, D5).

## Constraints

- `MaskingService` is the **only** place IP coarsening, fingerprint stripping,
  identity-field suppression and redirect-event column selection live after this
  subtask; no command or export handler branches on role for masking.
- No full-IP code path exists anywhere (storage, API, or export) — removing any
  `ips:read_full` conditional left by an earlier draft is in scope.
- `PrivacyPolicy::Config` carries no secret; adding a secret-bearing field is
  forbidden (the Settings view renders it, subtask 02 D5).

## Security requirements

This subtask owns these standing requirements (threat model §"Standing
requirements for implementers"):

- **3 [T-221]** — behaviour-preserving rewire; task 05.0/04.0 tests stay green;
  parity test pins absent-not-null, `ip_coarse` form, and no-hash output.
- **4 [T-222]** — `MaskingService` is the only identity/event suppression path;
  `clickEventColumns` is shared by the live read and the export; no bespoke
  export row builder.
- **17 [C5/ADR §11]** — masked-out fields are **absent**, not `null`.

## Tests / success criteria

Unit tests under `tests/unit/admin/` (prefix `admin__`); see subtask 04.

- [ ] `MaskingService`/`PrivacyPolicy` implement the uniform coarse/masked-IP +
      surrogate-id + hash-only matrix from ADR 0004 §11.
- [ ] Task 05.0 `ip.*`/`fingerprint.*` handlers and the task 04.0
      `analytics.link_events` projection call `MaskingService`; output emits no
      full IP, no raw fingerprint component, and no `*_hash`/`client_id_hash`.
- [ ] Masked-out fields are absent from responses, not `null`.
- [ ] A characterization test pins task 05.0/04.0 output byte-identical after the
      rewire (behaviour-preserving, T-221).
</content>
</invoke>
