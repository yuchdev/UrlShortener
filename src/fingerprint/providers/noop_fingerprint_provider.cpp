#include "url_shortener/fingerprint/providers/noop_fingerprint_provider.hpp"

namespace url_shortener
{
namespace fingerprint
{

FingerprintProvider NoopFingerprintProvider::id() const
{
    return FingerprintProvider::noop;
}

bool NoopFingerprintProvider::produce(const FingerprintProviderInput& input,
                                      ProviderOutcome* out,
                                      std::string* /*error*/) const
{
    (void)input;
    if (out == nullptr) {
        return false;
    }
    *out = ProviderOutcome {};
    out->provider = FingerprintProvider::noop;
    // No payload is forwarded and nothing is verified: the normalizer yields a
    // minimal/empty, zero-confidence envelope (requirement 4).
    out->raw_payload.clear();
    out->confidence_ceiling = 0.0;
    out->pro_verified = false;
    return true;
}

}  // namespace fingerprint
}  // namespace url_shortener
