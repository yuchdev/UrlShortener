#pragma once

#include <string>

#include "url_shortener/fingerprint/i_fingerprint_pro_client.hpp"
#include "url_shortener/fingerprint/i_fingerprint_provider.hpp"

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief The Fingerprint Pro provider: the production provider, server-verified
 * through an injected @ref IFingerprintProClient (subtask 01, requirement 2;
 * ADR 0004 §10).
 *
 * **No outbound HTTP is constructed this milestone (T-216 / standing
 * requirement 15).** Verification goes through the injected client — the
 * shipped implementation is the test-only fixture-backed fake. On a verified
 * request the outcome reaches the full confidence ceiling
 * (@ref k_pro_verified_confidence_ceiling) and carries the provider's
 * authoritative visitor id; on an unverified/failed request the outcome is
 * treated as unverified identity (ceiling @ref
 * k_pro_unverified_confidence_ceiling). The raw payload is forwarded to the
 * normalizer (the one JSON parser, C1); this provider parses no
 * provider-specific JSON itself.
 */
class FingerprintProProvider : public IFingerprintProvider
{
public:
    /**
     * @brief Constructs the provider over an injected verification client.
     * @param client The verification seam. **Borrowed by reference; it must
     * outlive this provider.** Never owns or logs the API key.
     */
    explicit FingerprintProProvider(IFingerprintProClient& client);

    /**
     * @brief The provider id (`fingerprint_pro`).
     * @return @ref FingerprintProvider::fingerprint_pro.
     */
    FingerprintProvider id() const override;

    /**
     * @brief Produces a `fingerprint_pro` outcome, verifying through the
     * injected client.
     *
     * When @ref FingerprintProviderInput::provider_request_id is present the
     * client is asked to verify it; a verified result sets `pro_verified`, the
     * authoritative visitor id, and the full confidence ceiling. A missing
     * request id or a verification that fails/does-not-verify yields an
     * unverified outcome (never an error for an input reason).
     * @param input Supplies the raw payload and the verification request id.
     * @param[out] out Receives the outcome; must be non-null.
     * @param[out] error Unused on success; left untouched (a verification
     * transport error degrades to an unverified outcome rather than failing).
     * @return `true` on success; `false` only when @p out is null.
     */
    bool produce(const FingerprintProviderInput& input,
                 ProviderOutcome* out,
                 std::string* error) const override;

private:
    ///< The injected verification seam; borrowed, must outlive this provider.
    IFingerprintProClient& m_client;
};

}  // namespace fingerprint
}  // namespace url_shortener
