#pragma once

#include <string>

#include "url_shortener/fingerprint/i_fingerprint_provider.hpp"

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief The no-op provider: yields a minimal, zero-confidence outcome
 * (subtask 01, requirement 4).
 *
 * The default (`--fingerprint-provider=noop`) and the test/minimal provider. It
 * parses nothing and verifies nothing; the normalizer turns its outcome into a
 * minimal/empty envelope. Its identity is unverified client identity (D1 /
 * T-204), so its confidence ceiling is `0` and the suspicion analyzer caps its
 * influence. Stateless and thread-safe.
 */
class NoopFingerprintProvider : public IFingerprintProvider
{
public:
    /**
     * @brief The provider id (`noop`).
     * @return @ref FingerprintProvider::noop.
     */
    FingerprintProvider id() const override;

    /**
     * @brief Produces a minimal, zero-confidence, empty-payload outcome.
     * @param input Ignored (no payload is parsed and no verification occurs).
     * @param[out] out Receives the minimal outcome; must be non-null.
     * @param[out] error Unused on success; left untouched.
     * @return `true` on success; `false` only when @p out is null.
     */
    bool produce(const FingerprintProviderInput& input,
                 ProviderOutcome* out,
                 std::string* error) const override;
};

}  // namespace fingerprint
}  // namespace url_shortener
