#pragma once

#include <string>

#include "url_shortener/fingerprint/fingerprint_envelope.hpp"

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief Confidence ceiling (max trust) of the unverified `thumbmark` provider.
 *
 * Strictly below @ref k_pro_verified_confidence_ceiling so unverified client
 * identity can never match a server-verified result's trust (D1 / T-204).
 */
constexpr double k_thumbmark_confidence_ceiling = 0.5;

/**
 * @brief Confidence ceiling of a Fingerprint Pro result that could **not** be
 * server-verified (treated as unverified client identity, D1 / T-204).
 */
constexpr double k_pro_unverified_confidence_ceiling = 0.5;

/**
 * @brief Confidence ceiling of a **server-verified** Fingerprint Pro result
 * (the only identity permitted to reach full trust).
 */
constexpr double k_pro_verified_confidence_ceiling = 1.0;

/**
 * @brief The inbound, provider-agnostic input a provider turns into a
 * @ref ProviderOutcome (subtask 01).
 *
 * Both fields are attacker-authored and untrusted; a provider forwards the raw
 * payload to @ref FingerprintNormalizer (the one JSON parser, contract C1) and
 * never parses provider-specific JSON itself.
 */
struct FingerprintProviderInput
{
    ///< The raw provider payload text (client-sent JSON), already size-bounded
    ///< by the handler. Parsed only by @ref FingerprintNormalizer.
    std::string raw_payload;

    ///< The provider request/token used for Fingerprint Pro verification; empty
    ///< for providers that do not verify. Never a secret itself.
    std::string provider_request_id;
};

/**
 * @brief A provider-specific result (subtask 01).
 *
 * Carries the raw payload forward to @ref FingerprintNormalizer plus the trust
 * metadata a provider contributes (its confidence ceiling and, for
 * `fingerprint_pro`, the server-verification outcome). Provider-specific JSON
 * shapes never escape the normalizer; this struct holds only the raw text and
 * normalized scalars (contract C1).
 */
struct ProviderOutcome
{
    ///< The provider that produced this outcome (becomes the envelope and
    ///< stored `provider`; never a client string).
    FingerprintProvider provider = FingerprintProvider::noop;

    ///< The raw provider payload the normalizer parses; empty for the noop
    ///< provider (which yields a minimal/empty envelope).
    std::string raw_payload;

    ///< The maximum confidence this provider's identity may reach (one of the
    ///< `k_*_confidence_ceiling` constants); the normalizer caps the parsed
    ///< confidence by it (D1 / T-204).
    double confidence_ceiling = 0.0;

    ///< `true` only when Fingerprint Pro authoritatively verified the request
    ///< (exempts the identity from the unverified cap in subtask 02).
    bool pro_verified = false;

    ///< The authoritative verified visitor id (Fingerprint Pro only); when
    ///< non-empty and @ref pro_verified, the normalizer uses it as the envelope
    ///< `visitor_id_value`. Never a hash.
    std::string verified_visitor_id;

    ///< The provider request id echoed by verification (diagnostic); never a
    ///< stored join key.
    std::string verified_request_id;

    ///< The provider's verification confidence in `[0,1]` (used as the envelope
    ///< confidence when @ref pro_verified).
    double verified_confidence = 0.0;
};

/**
 * @brief The provider strategy abstraction (subtask 01; ADR 0004 §10).
 *
 * A concrete provider turns a @ref FingerprintProviderInput (an inbound client
 * payload + optional Pro verification) into a @ref ProviderOutcome consumed
 * **only** by @ref FingerprintNormalizer. Selection is config-driven
 * (`--fingerprint-provider`); switching the provider changes the strategy with
 * no call-site change. Expected failures use the `bool` + `*error` convention
 * and never throw.
 */
class IFingerprintProvider
{
public:
    /**
     * @brief Virtual destructor; implementations may be destroyed through a
     * base pointer.
     */
    virtual ~IFingerprintProvider() = default;

    /**
     * @brief The provider this strategy implements (its stored `provider`).
     * @return The fixed @ref FingerprintProvider enumerator.
     */
    virtual FingerprintProvider id() const = 0;

    /**
     * @brief Produces a provider-specific outcome from @p input.
     *
     * Does **not** parse provider JSON (that is the normalizer's sole job, C1)
     * beyond an optional verification round-trip for `fingerprint_pro`.
     * @param input The inbound raw payload + optional verification request id.
     * @param[out] out Receives the outcome on success; must be non-null; left
     * unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a values-free
     * reason; left untouched on success.
     * @return `true` on success; `false` only when @p out is null (no provider
     * in this milestone fails for an input reason — verification failure yields
     * an unverified outcome, not an error).
     */
    virtual bool produce(const FingerprintProviderInput& input,
                         ProviderOutcome* out,
                         std::string* error) const = 0;
};

}  // namespace fingerprint
}  // namespace url_shortener
