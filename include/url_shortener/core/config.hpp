#pragma once

#include <cstdint>
#include <optional>
#include <string>

/**
 * @brief TLS runtime configuration consumed by `HttpServer` when
 * constructing the `ssl::context` for the HTTPS listener.
 */
struct TlsConfig
{
    /**
     * @brief Client certificate verification mode for mTLS.
     */
    enum class ClientAuthMode
    {
        ///< No client certificate is requested or verified.
        none,

        ///< A client certificate is requested but not required;
        ///< connections without a certificate are accepted.
        optional,

        ///< A valid client certificate is required; the connection
        ///< is rejected if the client does not present one.
        required
    };

    ///< Enables the TLS listener when `true`.
    bool enabled = false;

    ///< HTTPS listening port.
    uint16_t port = 443;

    ///< Filesystem path to the PEM certificate chain.
    std::string certificate_chain_file;

    ///< Filesystem path to the PEM private key. Never log the key
    ///< contents.
    std::string private_key_file;

    ///< Optional passphrase for an encrypted private key; absent
    ///< means the key is unencrypted. Treat as a secret.
    std::optional<std::string> private_key_passphrase;

    ///< Optional CA bundle file used to verify client certificates.
    std::optional<std::string> ca_file;

    ///< Optional CA directory used to verify client certificates.
    std::optional<std::string> ca_path;

    ///< Minimum allowed TLS protocol version.
    std::string min_version = "TLS1.2";

    ///< Colon-separated TLS 1.3 cipher suite names passed to
    ///< OpenSSL's `SSL_CTX_set_ciphersuites`.
    std::string cipher_suites =
        "TLS_AES_256_GCM_SHA384:TLS_AES_128_GCM_SHA256:TLS_CHACHA20_POLY1305_"
        "SHA256";

    ///< Colon-separated TLS 1.2 cipher string passed to
    ///< OpenSSL's `SSL_CTX_set_cipher_list`.
    std::string ciphers =
        "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-RSA-AES256-GCM-SHA384:"
        "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305:"
        "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256";

    ///< Colon-separated ECDHE curves/groups passed to OpenSSL.
    std::string curves = "X25519:P-256";

    ///< ALPN protocol list advertised to clients.
    std::string alpn = "http/1.1";

    ///< Enables TLS session tickets; `false` by default to preserve
    ///< forward secrecy.
    bool session_tickets = false;

    ///< Enables the server-side TLS session cache.
    bool session_cache = true;

    ///< Enables OCSP stapling when supported by the OpenSSL build.
    bool ocsp_stapling = false;

    ///< Client certificate verification mode (mTLS).
    ClientAuthMode client_auth_mode = ClientAuthMode::none;
};

/**
 * @brief Runtime configuration for the dedicated loopback admin console
 * listener (ADR 0004 §1).
 *
 * Parsed from `--admin-*` CLI flags and the `URL_SHORTENER_ADMIN_CSRF_KEY`
 * environment variable by `src/cli_parser.cpp`. The admin listener is a
 * sibling of the public `HttpServer`, constructed only in server mode and only
 * when @ref enabled is `true`, so `cmd`/`tui`/`serve-stdio` bind nothing
 * (milestone contract C5). It is off by default (security-load-bearing, like
 * `command_api_enabled`).
 */
struct AdminConfig
{
    ///< Constructs the admin listener when `true`. Off by default; enabling it
    ///< exposes the session-authenticated admin surface on @ref bind_address.
    bool enabled = false;

    ///< Admin listener bind address. Loopback (`127.0.0.1`) by default. A
    ///< non-loopback value is **refused** at config validation: the listener
    ///< serves plain HTTP with the cookie's `Secure` flag omitted, so a
    ///< non-loopback bind would leak the session token on the wire (threat
    ///< model 0002-01.0 T-135/IMPL-1/R7). Admin TLS is not implemented yet.
    std::string bind_address = "127.0.0.1";

    ///< Admin listener TCP port.
    uint16_t port = 9000;

    ///< Filesystem root of the built SPA served under `/admin`. Static assets
    ///< require no session (the login page must load unauthenticated).
    std::string assets_dir = "web/admin/dist";

    ///< Directory holding the authoritative admin auth + audit SQLite store
    ///< (`<data_dir>/admin_auth.db`), shared by the `admin-create-first-admin`
    ///< CLI and the server so both resolve the **same** store from the same
    ///< config (ADR 0004 §4/§12, threat model R16/R17). There is **no**
    ///< CWD-relative silent default: when @ref enabled is `true` this must be
    ///< set (via `--admin-data-dir`), otherwise admin startup and the
    ///< first-admin CLI fail fast with a clear message. The DB file is created
    ///< `0600` and its schema is applied through the versioned migration runner
    ///< (never inline DDL).
    std::string data_dir;

    ///< Idle-timeout window in seconds: a session is treated as unauthenticated
    ///< once `now - lastUsedAt` exceeds this (threat model T-130).
    uint32_t session_idle_seconds = 1800;

    ///< Absolute session lifetime in seconds, passed to `AuthBrokerService` as
    ///< its `sessionLifetime` and used as the cookie `Max-Age`.
    uint32_t session_absolute_seconds = 28800;

    ///< Maximum login attempts per `(peer, username)` within
    ///< @ref login_rate_window_seconds before `429 rate_limited` (no credential
    ///< check). A global per-peer cap applies independently (T-136/R8).
    std::uint64_t login_rate_limit = 10;

    ///< Length in seconds of the fixed login-throttle window.
    std::uint32_t login_rate_window_seconds = 60;

    ///< Maximum admin list-route requests (e.g. `GET /admin/api/v1/url-pairs`)
    ///< permitted per authenticated **session** within
    ///< @ref admin_list_rate_window_seconds before `429 rate_limited` (no
    ///< command executed). Keyed on the session id, never the peer — every
    ///< loopback admin peer shares one address, so a per-peer key would be
    ///< useless (security review T-150). A value of `0` **disables** the list
    ///< throttle.
    std::uint64_t admin_list_rate_limit = 120;

    ///< Length in seconds of the fixed admin list-route throttle window. Must
    ///< be
    ///< `> 0` (a zero window is an invalid fixed-window policy). Ignored when
    ///< @ref admin_list_rate_limit is `0`.
    std::uint32_t admin_list_rate_window_seconds = 60;

    ///< Maximum admin **mutation** requests (`PATCH`/`POST` on a declarative
    ///< mutation route, e.g. `PATCH /admin/api/v1/url-pairs/{slug}`) permitted
    ///< per authenticated **session** within
    ///< @ref admin_mutation_rate_window_seconds before `429 rate_limited` (no
    ///< command executed, no audit row beyond the existing bounded deny path).
    ///< A **separate, smaller** budget than @ref admin_list_rate_limit so a
    ///< read-heavy page cannot starve an operator's disable action, and a flood
    ///< of denied mutations cannot grow `admin_audit_log` at request rate
    ///< (threat model 0002-04.0 T-162). Keyed on the session id, never the
    ///< shared loopback peer. A value of `0` **disables** the mutation
    ///< throttle.
    std::uint64_t admin_mutation_rate_limit = 30;

    ///< Length in seconds of the fixed admin mutation-route throttle window.
    ///< Must be `> 0` (a zero window is an invalid fixed-window policy).
    ///< Ignored when @ref admin_mutation_rate_limit is `0`.
    std::uint32_t admin_mutation_rate_window_seconds = 60;

    ///< Maximum admin **identity** read requests (list/get/related on the
    ///< `visitor.*`/`fingerprint.*`/`ip.*` routes) permitted per authenticated
    ///< **session** within @ref admin_identity_rate_window_seconds before
    ///< `429 rate_limited` (no command executed). A **separate, smaller**
    ///< budget than @ref admin_list_rate_limit because the identity explorer is
    ///< the highest-value exfiltration surface (whole-graph scrape, threat
    ///< model T-178). Keyed on the session id, never the shared loopback peer.
    ///< Default `30`; a value of `0` **disables** the identity throttle.
    std::uint64_t admin_identity_rate_limit = 30;

    ///< Length in seconds of the fixed admin identity-route throttle window
    ///< (default `60`). Must be `> 0`. Also the de-duplication window for the
    ///< bounded values-free identity read-audit rows (one row per
    ///< `(session, command)` per window, T-174). Ignored for the throttle when
    ///< @ref admin_identity_rate_limit is `0`.
    std::uint32_t admin_identity_rate_window_seconds = 60;

    ///< Retention age in days for the identity/tracking tables this task owns
    ///< (`tracking_event`, `fingerprint_signal`,
    ///< `fingerprint_regeneration_event`): a row older than this is deleted by
    ///< the background @ref url_shortener::admin::IdentityRetentionJob
    ///< (time-only, bounded batches, injected clock, ADR 0004 §12, threat model
    ///< T-179). Identity summaries
    ///< (`visitor_profile`/`fingerprint`/`ip_address`) are retained while
    ///< referenced. Default **90**, with a hard **floor of 7** — a value below
    ///< the floor (incl. `0` or negative), which would risk a "delete
    ///< everything", is **refused at startup**.
    std::int32_t admin_identity_retention_days = 90;

    ///< Retention age in days for BOTH audit trails (`admin_audit_log` and the
    ///< broker's `auth_audit_log`): a row older than this is deleted by the
    ///< background @ref url_shortener::admin::AdminAuditRetentionJob
    ///< (time-only, bounded batches, ADR 0004 §12, threat model T-194). Default
    ///< **365**, with a hard **minimum floor of 30** — the audit trail is the
    ///< only tamper/erasure surface, so a value below the floor (incl. `0` or
    ///< negative) is a security-load-bearing misconfiguration and is **refused
    ///< at startup** (there is no "delete everything" and no future-cutoff
    ///< path). One flag governs both trails with the same floor.
    std::int32_t admin_audit_retention_days = 365;

    ///< HMAC-SHA256 key used to derive CSRF tokens from session ids
    ///< (`csrf = hex(HMAC(csrf_key, session.id))`). Random per start by
    ///< default.
    ///< **Secret**: never logged and never surfaced in `system.info`
    ///< (threat model T-146/R18). Must be >= 32 bytes; a short/empty key fails
    ///< closed at startup (T-133/R4).
    std::string csrf_key;

    ///< Reserved TLS settings for a future admin-TLS session. **Not
    ///< implemented** in this milestone: the admin listener serves plain HTTP
    ///< on loopback only, `--admin-tls-enabled true` fails validation, and this
    ///< block is not read. Kept so the field exists for the follow-up that adds
    ///< a TLS admin session (which will set the cookie `Secure`).
    TlsConfig tls;
};

/**
 * @brief Runtime configuration for fingerprint collection and public tracking
 * ingest (ADR 0004 §10, Task 06.0 subtask 01).
 *
 * Parsed from `--fingerprint-*` CLI flags and the
 * `URL_SHORTENER_FINGERPRINT_PRO_API_KEY` environment variable by
 * `src/cli_parser.cpp`. There is **no** `fingerprinting:` YAML block and no
 * `mode:` switch (dropped — ADR 0004 §10). Tracking is off by default and,
 * at wiring time (subtask 06), has effect only with `--admin-enabled`; without
 * it tracking is forced off with a clear startup message. The provider,
 * thresholds, and rate-limit settings are consumed by subtasks 02 (analyzer),
 * 03 (handlers), and 06 (queue/worker); this struct only carries them.
 */
struct FingerprintConfig
{
    ///< Enables the public tracking endpoints (subtask 03). Off by default
    ///< (security-load-bearing). Has effect only with `--admin-enabled`
    ///< (enforced at wiring time, subtask 06).
    bool tracking_enabled = false;

    ///< Selected provider label: `noop` (default), `thumbmark`, or
    ///< `fingerprint_pro`. Validated at parse time; kept as a string so this
    ///< header does not depend on the fingerprint module (subtask 06 maps it to
    ///< `fingerprint::FingerprintProvider`).
    std::string provider = "noop";

    ///< Risk score at/above which the level is `medium` (default `25`; consumed
    ///< by subtask 02's `SuspicionAnalyzer`/`RiskScore`).
    std::uint32_t risk_medium = 25;

    ///< Risk score at/above which the level is `high` (default `50`).
    std::uint32_t risk_high = 50;

    ///< Risk score at/above which the level is `critical` (default `75`).
    std::uint32_t risk_critical = 75;

    ///< Max accepted tracking POSTs per peer per @ref
    ///< tracking_rate_window_seconds (default `60`; subtask 03). Keyed on the
    ///< TCP peer only, never a header.
    std::uint64_t tracking_rate_limit = 60;

    ///< Length in seconds of the per-peer tracking throttle window (default
    ///< `60`). Must be `> 0`.
    std::uint32_t tracking_rate_window_seconds = 60;

    ///< Beast parser `body_limit` in bytes for the tracking routes (default
    ///< `16384`; subtask 03/G6). Must be `> 0` and
    ///< `<= ServerConfig::max_request_body_bytes` (65536).
    std::uint32_t tracking_max_body_bytes = 16384;

    ///< `tracking::BoundedTrackingQueue` capacity in items (default `512`;
    ///< subtask 06). Must be `> 0`. Excess is dropped-on-overflow.
    std::uint32_t tracking_queue_capacity = 512;

    ///< Worker drain batch size per write transaction (default `32`; subtask
    ///< 06). Must be `> 0` and `<= tracking_queue_capacity`.
    std::uint32_t tracking_batch_size = 32;

    ///< Worker drain cadence in ms, bounding the tracking write rate (default
    ///< `500`; subtask 06). Must be `> 0`.
    std::uint32_t tracking_flush_interval_ms = 500;

    ///< `PRAGMA busy_timeout` in ms on the worker's own SQLite connection
    ///< (default `250`; subtask 06). Must be `> 0`.
    std::uint32_t tracking_busy_timeout_ms = 250;

    ///< Fingerprint Pro API key, read from
    ///< `URL_SHORTENER_FINGERPRINT_PRO_API_KEY` at startup and held in memory
    ///< only. **Secret**: never logged, never in `system.info`, never reflected
    ///< in an error (treat under `observability::redactSecretValue`). Unused
    ///< this milestone (no outbound HTTP client, T-216).
    std::string pro_api_key;
};

/**
 * @brief Top-level server runtime configuration, parsed from CLI
 * flags by `src/cli_parser.cpp` and injected into `HttpServer`,
 * `LinkService`, and the application layer.
 */
struct ServerConfig
{
    ///< Plaintext HTTP listening port.
    uint16_t http_port = 8000;

    ///< Bind address for the **public** HTTP and HTTPS listeners. Defaults to
    ///< `0.0.0.0` (all IPv4 interfaces) — the historical behaviour, unchanged —
    ///< so existing deployments keep binding every interface. Set it to a
    ///< specific literal (`127.0.0.1`, `::1`, or an interface address) to
    ///< restrict exposure (security review T-156). Validated at parse time as
    ///< an IPv4/IPv6 address literal; a hostname or malformed value fails fast.
    ///< Applied to every public acceptor (plain and TLS); the loopback-only
    ///< admin listener uses @ref AdminConfig::bind_address instead.
    std::string http_bind_address = "0.0.0.0";

    ///< Enables the plaintext HTTP listener.
    bool http_enabled = true;

    ///< Redirects HTTP traffic to HTTPS when both listeners are active.
    bool http_redirect_to_https = false;

    ///< Optional HSTS `max-age` directive in seconds; absent
    ///< disables the HSTS header.
    std::optional<uint32_t> hsts_max_age;

    ///< Aborts startup on an invalid TLS configuration instead of
    ///< silently downgrading.
    bool fail_fast_on_invalid_tls_config = true;

    ///< Nested TLS configuration block.
    TlsConfig tls;

    ///< Base URL prepended to slugs when constructing `short_url`
    ///< fields (e.g. `"https://short.example.com"`). Must be an
    ///< absolute HTTP/HTTPS URL with no path; validated and
    ///< normalized by `normalizeAndValidateBaseDomain` at startup.
    std::string shortener_base_domain = "http://localhost:8000";

    ///< Default redirect type applied when a link is created
    ///< without an explicit type; accepted values: `"temporary"`
    ///< (HTTP 302) and `"permanent"` (HTTP 301).
    std::string shortener_default_redirect_type = "temporary";

    ///< Default link lifetime in seconds applied at creation time
    ///< when the request omits `expires_at`; absent means links
    ///< do not expire by default.
    std::optional<uint32_t> shortener_default_expiry_seconds;

    ///< Length in characters of randomly generated slugs.
    uint32_t shortener_generated_slug_length = 7;

    ///< When `false`, target URLs resolving to private/loopback
    ///< hosts are rejected (SSRF guard).
    bool shortener_allow_private_targets = false;

    ///< Enables click-event analytics collection.
    bool analytics_enabled = true;

    ///< Capacity of the in-memory `BoundedClickEventQueue` in
    ///< events; excess events are silently dropped
    ///< (`EnqueueResult::DroppedFull`) rather than blocking the
    ///< redirect path.
    uint32_t analytics_queue_capacity = 1024;

    ///< HMAC-SHA256 key used to hash raw client identifiers before
    ///< analytics storage. Treat as a secret — never log this
    ///< value verbatim (use
    ///< `observability::redactSecretValue` before logging).
    std::string analytics_client_hash_salt = "dev-analytics-salt";

    ///< Maximum accepted `X-Request-Id` header value length in bytes.
    uint32_t request_id_max_length = 64;

    ///< Maximum request body size in bytes; larger requests are rejected.
    uint32_t max_request_body_bytes = 65536;

    ///< Maximum request-target (path + query) length in bytes.
    uint32_t max_request_target_length = 2048;

    ///< Maximum number of `POST /api/v1/links` (and the compat
    ///< `POST /api/v1/short-urls`) creations permitted per client peer
    ///< address within `link_create_rate_window_seconds`. The create
    ///< throttle (threat model T-75) is **on by default**; the default
    ///< of 30 creates / 60 s / peer bounds abusive create bursts out of
    ///< the box. A value of `0` **disables** the throttle entirely (the
    ///< documented off switch): no `Allow` call is made and every create
    ///< proceeds. Keyed only on the TCP peer address (never an
    ///< `X-Forwarded-For`/`Forwarded` header); the redirect fast path and
    ///< the CLI are never throttled.
    std::uint64_t link_create_rate_limit = 30;

    ///< Length in seconds of the fixed window the create throttle
    ///< (`link_create_rate_limit`) counts within. Must be `> 0` (a zero
    ///< window is an invalid rate-limit policy). Default 60 s, giving the
    ///< default 30-creates-per-minute-per-peer bound. Ignored when
    ///< `link_create_rate_limit == 0` (throttle disabled).
    std::uint32_t link_create_rate_window_seconds = 60;

    ///< Enables the opt-in generic command API surface and the gated
    ///< `GET /api/v1/links` list route (milestone 0006 Task 04.0 subtask 08).
    ///< **Off by default**: this server has no authentication in front of its
    ///< REST routes, so all of the new HTTP surface that can enumerate links or
    ///< run arbitrary registered commands stays disabled until Milestone 0002
    ///< supplies real sessions (threat model T-64). When `false`, a gated route
    ///< answers exactly like an unmatched route, so no caller — authenticated
    ///< or not — can reach it. The default is security-load-bearing; changing
    ///< it requires a security-auditor sign-off. Not read from the environment.
    bool command_api_enabled = false;

    ///< Role the gated command-API callers run as: `"user"` (read-only,
    ///< default) or `"admin"`. `"admin"` is honoured **only** when the
    ///< request's TCP peer is loopback (`is_loopback_peer`); for every other
    ///< case — role
    ///< `"user"`, or role `"admin"` from a non-loopback or absent peer — the
    ///< caller runs as `User` (fail-closed, threat model T-64/T-65). Behind a
    ///< same-host reverse proxy every peer is loopback, so keep `"user"` there;
    ///< `X-Forwarded-For` is never honoured. Not a secret and not read from the
    ///< environment; the only accepted values are `"user"` and `"admin"`.
    std::string command_api_role = "user";

    ///< Path of the storage configuration YAML selecting the
    ///< metadata/cache/analytics/rate_limit backends; `std::nullopt`
    ///< (no `--storage-config` flag and no
    ///< `URL_SHORTENER_STORAGE_CONFIG` env var) means the legacy
    ///< default in-memory backend. Recorded verbatim at parse time:
    ///< no `~` expansion, existence check, or canonicalization
    ///< happens here. The bootstrap opens and validates the file and
    ///< resolves a relative path against the process working
    ///< directory.
    std::optional<std::string> storage_config_path;

    ///< Dedicated loopback admin-console listener configuration (ADR 0004 §1);
    ///< off by default. Constructed only in server mode when `admin.enabled`.
    AdminConfig admin;

    ///< Fingerprint collection and public tracking ingest configuration
    ///< (ADR 0004 §10, Task 06.0); tracking off by default.
    FingerprintConfig fingerprint;
};
