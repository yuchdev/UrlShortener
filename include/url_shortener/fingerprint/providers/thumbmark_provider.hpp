#pragma once

#include <string>

#include "url_shortener/fingerprint/i_fingerprint_provider.hpp"

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief The ThumbmarkJS provider: the single local/dev fallback (subtask 01,
 * requirement 3; ADR 0004 §10).
 *
 * **Limitations (binding, D1 / T-204).** ThumbmarkJS is a *browser-only*
 * fingerprinting library: its `visitorId`/fingerprint value is computed
 * entirely in the client, is trivially *spoofable*, and is *unverifiable
 * server-side*. Its identity is therefore unverified client identity —
 * poisoning of the open-source-fallback identity graph is an accepted residual
 * for this no-Pro run (T-216). Accordingly this provider forwards the client
 * payload unchanged (the normalizer is the one parser) but stamps a confidence
 * ceiling
 * (@ref k_thumbmark_confidence_ceiling) strictly below a server-verified
 * `fingerprint_pro` result, so the suspicion analyzer (subtask 02) can cap its
 * influence and no single client-asserted signal can reach `critical` alone.
 * Stateless and thread-safe.
 */
class ThumbmarkProvider : public IFingerprintProvider
{
public:
    /**
     * @brief The provider id (`thumbmark`).
     * @return @ref FingerprintProvider::thumbmark.
     */
    FingerprintProvider id() const override;

    /**
     * @brief Produces a `thumbmark` outcome: the raw payload forwarded to the
     * normalizer with the unverified confidence ceiling applied.
     * @param input Supplies the raw client payload (no server verification).
     * @param[out] out Receives the outcome; must be non-null.
     * @param[out] error Unused on success; left untouched.
     * @return `true` on success; `false` only when @p out is null.
     */
    bool produce(const FingerprintProviderInput& input,
                 ProviderOutcome* out,
                 std::string* error) const override;
};

}  // namespace fingerprint
}  // namespace url_shortener
