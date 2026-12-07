#pragma once

#include <string>

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief The normalized outcome of a Fingerprint Pro server-side verification
 * (subtask 01; ADR 0004 §10).
 *
 * Returned by @ref IFingerprintProClient::verify. Carries only normalized,
 * non-secret values; never the Fingerprint Pro API key and never raw provider
 * JSON (threat model T-216 / standing requirement 15).
 */
struct FingerprintProVerification
{
    ///< `true` when the provider authoritatively verified the request (the
    ///< identity may then reach the top confidence and is exempt from the
    ///< unverified-identity cap, D1 / T-204); `false` when the request could
    ///< not be verified (treated as unverified).
    bool verified = false;

    ///< The provider's authoritative raw visitor identifier (used in place of
    ///< the client-claimed value when @ref verified). May be empty; never a
    ///< hash.
    std::string visitor_id;

    ///< The provider's request id echoed back (diagnostic). May be empty.
    std::string request_id;

    ///< The provider's confidence in `[0,1]` for a verified request.
    double confidence = 0.0;
};

/**
 * @brief The minimal injected seam for Fingerprint Pro server-side verification
 * (subtask 01; ADR 0004 §10).
 *
 * **No outbound HTTP client is constructed in this milestone (T-216 / standing
 * requirement 15).** The only shipped implementation is the test-only,
 * fixture-backed `FixtureFingerprintProClient`; a real `HttpFingerprintProClient`
 * is a future seam, off by default. The Fingerprint Pro API key is a secret: an
 * implementation must never log it, place it in `system.info`, or reflect it in
 * an error.
 *
 * Expected failures use the `bool` + `*error` convention and never throw.
 */
class IFingerprintProClient
{
public:
    /**
     * @brief Virtual destructor; implementations may be destroyed through a base
     * pointer.
     */
    virtual ~IFingerprintProClient() = default;

    /**
     * @brief Verifies the Fingerprint Pro request identified by @p request_id.
     *
     * A completed call (whether or not the request verified) returns `true` and
     * fills @p out; `out->verified` distinguishes a verified from an
     * unverified-but-answered request. A transport/parse failure returns
     * `false` with @p error set to a values-free reason code (never echoing the
     * request id, payload, or the API key).
     * @param request_id The provider request/token to verify (never a secret
     * itself; the API key lives only inside the implementation).
     * @param[out] out Receives the normalized verification outcome on a
     * completed call; must be non-null; left unmodified on failure.
     * @param[out] error If non-null and the call fails, receives a values-free
     * reason; left untouched on success.
     * @return `true` on a completed verification call (verified or not);
     * `false` only on a transport/parse failure or when @p out is null.
     */
    virtual bool verify(const std::string& request_id,
                        FingerprintProVerification* out,
                        std::string* error) = 0;
};

}  // namespace fingerprint
}  // namespace url_shortener
