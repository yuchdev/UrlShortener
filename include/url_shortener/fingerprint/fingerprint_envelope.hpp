#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief The fixed set of fingerprint providers (ADR 0004 §10, Task 06.0).
 *
 * The provider the normalizer stamps onto a @ref ClientFingerprintEnvelope and
 * the only values ever written to `fingerprint.provider` (threat model
 * standing requirement 6 / T-212 / G4): a client-asserted provider string is
 * never persisted — the stored provider is always one of these three.
 * `FingerprintJsOss` is intentionally absent (dropped — ADR 0004 §10).
 */
enum class FingerprintProvider
{
    ///< No external fingerprinting; yields a minimal/empty, zero-confidence
    ///< envelope. The default (`--fingerprint-provider=noop`) and the
    ///< test/minimal provider. Treated as unverified client identity (D1 /
    ///< T-204): its influence on the suspicion analyzer is capped.
    noop,

    ///< ThumbmarkJS, a browser-only, spoofable, server-unverifiable fallback.
    ///< Treated as unverified client identity (D1 / T-204) and emits a strictly
    ///< lower confidence ceiling than a server-verified `fingerprint_pro`
    ///< result.
    thumbmark,

    ///< Fingerprint Pro, the production provider. Server-verified via the
    ///< injected @ref IFingerprintProClient fixture seam this milestone (no
    ///< outbound HTTP, T-216); a verified result is the only identity that may
    ///< reach the top confidence and is exempt from the unverified-identity
    ///< cap.
    fingerprint_pro
};

/**
 * @brief Returns the canonical lowercase wire/storage label of @p provider
 * (`noop` / `thumbmark` / `fingerprint_pro`).
 * @param provider The provider enumerator.
 * @return The fixed lowercase label; never a client-supplied string.
 */
std::string to_string(FingerprintProvider provider);

/**
 * @brief Parses a provider label into its @ref FingerprintProvider enumerator.
 *
 * The only accepted inputs are the three fixed labels; any other value
 * (including an empty string or a differently-cased token) is rejected so a
 * free client string can never select or become a provider.
 * @param text The candidate provider label (e.g. a CLI flag value or a client
 * field already validated by the handler).
 * @param[out] out Receives the parsed provider on success; must be non-null;
 * left unmodified on failure.
 * @return `true` when @p text is exactly `noop`, `thumbmark`, or
 * `fingerprint_pro` and @p out is non-null; `false` otherwise.
 */
bool parse_provider(std::string_view text, FingerprintProvider* out);

/**
 * @brief The typed, clamped, in-process carrier of a fingerprint's normalized
 * signal attributes (subtask 01).
 *
 * Every field is produced **only** by @ref FingerprintNormalizer from the
 * provider payload: numeric fields are clamped to their documented domain and
 * booleans are strictly `true`/`false` (threat model standing requirement 3 /
 * T-205). This struct is the carrier the `SuspicionAnalyzer` reads (subtask
 * 02); the length-bounded `{name, value}` rows that get persisted to
 * `fingerprint_signal` live separately in
 * @ref ClientFingerprintEnvelope::persisted_signals. No raw component
 * (canvas/audio/font/WebGL) field exists here or is ever stored (ADR 0004 §12).
 */
struct FingerprintSignals
{
    ///< Coarse browser family label (e.g. `Chrome`), control-stripped and
    ///< length-bounded; empty when the provider did not report it.
    std::string browser_family;

    ///< Coarse browser major version as text (e.g. `120`), control-stripped and
    ///< length-bounded; empty when not reported. Kept as text because it is a
    ///< persisted display signal, not a scored value.
    std::string browser_major_version;

    ///< Coarse OS family label (e.g. `Windows`); empty when not reported.
    std::string os_family;

    ///< Coarse device class label (e.g. `desktop`/`mobile`); empty when not
    ///< reported.
    std::string device_class;

    ///< `true` when the provider classified the client as an automated bot.
    bool bot = false;

    ///< `true` when the client is in a private/incognito browsing mode.
    bool incognito = false;

    ///< `true` when the client is behind a VPN.
    bool vpn = false;

    ///< `true` when the client is behind a proxy.
    bool proxy = false;

    ///< `true` when the client is on the Tor network.
    bool tor = false;

    ///< `true` when the client is using a private relay (e.g. iCloud Private
    ///< Relay).
    bool relay = false;

    ///< `true` when the client IP belongs to a datacenter/hosting range.
    bool datacenter = false;

    ///< `true` when the provider detected browser tampering/spoofing.
    bool tampering = false;

    ///< Provider confidence that tampering is present, clamped to `[0,1]`.
    double tampering_confidence = 0.0;

    ///< Provider ML/anomaly score in `[0,1]` (higher = more anomalous).
    double anomaly_score = 0.0;

    ///< `true` when an anti-detect / stealth browser was detected.
    bool anti_detect_browser = false;

    ///< `true` when the client appears to run inside a virtual machine.
    bool virtual_machine = false;

    ///< `true` when developer tools / automation instrumentation was detected.
    bool developer_tools = false;
};

/**
 * @brief One normalized, allowlisted, length-bounded fingerprint signal row
 * ready for persistence to `fingerprint_signal` (subtask 06's `AppendSignal`).
 *
 * The @ref name is always one of the fixed 18-name `signal_name` allowlist
 * (ADR 0004 §12) and the @ref value is already `StripControl`-ed and capped to
 * @ref FingerprintNormalizer::k_max_signal_value_bytes bytes by the normalizer,
 * so the writer stores it verbatim (threat model standing requirement 3 / 6).
 */
struct NormalizedSignal
{
    ///< The allowlisted `signal_name` (one of the fixed 18; ADR 0004 §12).
    std::string name;

    ///< The normalized, control-stripped, length-bounded value (never a raw
    ///< component, never a hash).
    std::string value;
};

/**
 * @brief The single normalized shape every provider payload is projected into
 * by @ref FingerprintNormalizer (contract C1; subtask 01).
 *
 * Provider-specific JSON never escapes the normalizer: downstream code
 * (the suspicion analyzer, the write pipeline) sees only this envelope.
 *
 * **Raw identifier values, never hashes (G1 / T-206, binding).** @ref
 * visitor_id_value and @ref fingerprint_value are the provider's **raw**
 * identifier strings; the write pipeline (subtask 06) computes every stored
 * `*_hash` from them via `analytics::IdentityHasher::hash(Kind, value)` over
 * the server salt. This envelope carries **no** `*_hash` field, and the
 * normalizer ignores any inbound field whose name ends in `_hash`, so a client
 * can never assert a stored join key.
 */
struct ClientFingerprintEnvelope
{
    ///< The provider that produced this envelope (stamped from the configured
    ///< provider, never a client string).
    FingerprintProvider provider = FingerprintProvider::noop;

    ///< The provider's request/verification id, control-stripped and bounded;
    ///< empty when absent. Diagnostic only; never a stored join key.
    std::string provider_request_id;

    ///< The provider's **raw** visitor identifier string (control-stripped,
    ///< bounded). Hashed server-side by the worker into `visitor_id_hash`;
    ///< never itself a hash and never persisted verbatim.
    std::string visitor_id_value;

    ///< The provider's **raw** fingerprint identifier string (control-stripped,
    ///< bounded). Hashed server-side by the worker into `fingerprint_hash`;
    ///< never itself a hash and never persisted verbatim.
    std::string fingerprint_value;

    ///< Effective provider confidence in `[0,1]`, already capped by the
    ///< provider's trust ceiling (unverified `thumbmark`/`noop` are strictly
    ///< below a verified `fingerprint_pro` result; D1 / T-204).
    double confidence = 0.0;

    ///< `true` only when this identity was genuinely server-verified by a live
    ///< Fingerprint Pro result (never this milestone — no outbound HTTP,
    ///< T-216). Keyed on verification, **not** the provider label: the
    ///< suspicion analyzer's unverified-identity cap (D1 / T-204) applies
    ///< whenever this is `false`, so a client-asserted `fingerprint_pro` (which
    ///< carries `pro_verified == false`) is capped exactly like
    ///< `thumbmark`/`noop` and cannot reach `critical` on client signals alone
    ///< (close-review H2). Set by
    ///< @ref FingerprintNormalizer from the authoritative provider outcome.
    bool pro_verified = false;

    ///< Client-reported collection time, UTC epoch seconds (`0` when absent).
    long long collected_at = 0;

    ///< Client-reported collection duration in milliseconds (`0` when absent).
    long long collection_duration_ms = 0;

    ///< The typed, clamped signal carrier the suspicion analyzer reads.
    FingerprintSignals signals;

    ///< The allowlisted, length-bounded `{name, value}` rows to persist to
    ///< `fingerprint_signal` (at most @ref FingerprintNormalizer::k_max_signals
    ///< rows; subtask 06 writes these verbatim).
    std::vector<NormalizedSignal> persisted_signals;
};

}  // namespace fingerprint
}  // namespace url_shortener
