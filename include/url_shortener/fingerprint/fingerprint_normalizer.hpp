#pragma once

#include <cstddef>
#include <string>

#include "url_shortener/fingerprint/fingerprint_envelope.hpp"
#include "url_shortener/fingerprint/i_fingerprint_provider.hpp"

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief The single place provider-specific fingerprint JSON is parsed
 * (contract C1; subtask 01; threat model standing requirement 3 / T-205).
 *
 * Projects a @ref ProviderOutcome onto the one normalized
 * @ref ClientFingerprintEnvelope shape. It is the **only** code that parses a
 * provider payload (using `commands/json_scan.hpp` + `core/utils.hpp` — no JSON
 * library). Hardening, all applied here so no later stage trusts raw input:
 * - the fixed 18-name `signal_name` allowlist (ADR 0004 §12) — any other name is
 *   dropped, never persisted;
 * - every numeric signal clamped to its domain (`confidence` / `anomaly_score` /
 *   `tampering_confidence` ∈ `[0,1]`); booleans strictly `true`/`false`;
 * - every persisted `signal_value` `StripControl`-ed and capped to
 *   @ref k_max_signal_value_bytes bytes;
 * - at most @ref k_max_signals persisted signals per payload;
 * - JSON nesting depth bounded to @ref k_max_json_depth and token/member count
 *   to @ref k_max_json_tokens — a payload exceeding either is dropped, not
 *   partially parsed (G6 / T-209).
 *
 * **No `*_hash` ever enters the envelope (G1 / T-206).** The normalizer reads
 * only raw identifier *values* and ignores any inbound field whose name ends in
 * `_hash`; the envelope carries no hash field at all (hashing is the worker's
 * job, subtask 06).
 *
 * Stateless and thread-safe; a single instance may be shared across threads.
 */
class FingerprintNormalizer
{
public:
    ///< Maximum JSON nesting depth accepted inside a payload value; a deeper
    ///< payload is dropped (G6 / T-209). A fixed constant, not a flag.
    static constexpr int k_max_json_depth = 32;

    ///< Maximum number of top-level members accepted in a payload (a token
    ///< proxy); a larger payload is dropped (G6 / T-209). Fixed constant.
    static constexpr std::size_t k_max_json_tokens = 1024;

    ///< Maximum persisted `fingerprint_signal` rows per payload (T-205). Fixed
    ///< constant.
    static constexpr std::size_t k_max_signals = 64;

    ///< Maximum length in bytes of a persisted `signal_value_bounded` (G4 /
    ///< T-205). Fixed constant.
    static constexpr std::size_t k_max_signal_value_bytes = 128;

    ///< Maximum length in bytes of a retained raw identifier value
    ///< (`visitor_id_value` / `fingerprint_value` / `provider_request_id`)
    ///< before it is hashed server-side; bounds a pathological client string.
    static constexpr std::size_t k_max_identifier_bytes = 256;

    /**
     * @brief Normalizes @p outcome into a @ref ClientFingerprintEnvelope.
     *
     * For the `noop` provider (or any empty payload) a minimal, zero-confidence
     * envelope is produced (success). Otherwise the raw payload is scanned once
     * within the bounds above; a scan failure or a bound violation drops the
     * payload (`false`). The effective confidence is capped by the provider's
     * ceiling, and for a server-verified Fingerprint Pro outcome the verified
     * visitor id / confidence are authoritative.
     * @param outcome The provider-specific outcome to project (its
     * `raw_payload` is the only JSON parsed).
     * @param[out] out Receives the normalized envelope on success; must be
     * non-null; cleared then filled; left cleared on failure.
     * @param[out] error If non-null and the call fails, receives a values-free
     * reason (a scan error code or a bound-violation code); never echoes any
     * part of the payload.
     * @return `true` when a valid envelope was produced (including the minimal
     * noop envelope); `false` when @p out is null, the payload is not a single
     * JSON object, or it violates a parse bound.
     */
    bool normalize(const ProviderOutcome& outcome,
                   ClientFingerprintEnvelope* out,
                   std::string* error) const;
};

}  // namespace fingerprint
}  // namespace url_shortener
