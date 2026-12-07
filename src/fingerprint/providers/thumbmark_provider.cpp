#include "url_shortener/fingerprint/providers/thumbmark_provider.hpp"

namespace url_shortener
{
namespace fingerprint
{

FingerprintProvider ThumbmarkProvider::id() const
{
    return FingerprintProvider::thumbmark;
}

bool ThumbmarkProvider::produce(const FingerprintProviderInput& input,
                                ProviderOutcome* out,
                                std::string* /*error*/) const
{
    if (out == nullptr) {
        return false;
    }
    *out = ProviderOutcome {};
    out->provider = FingerprintProvider::thumbmark;
    // ThumbmarkJS is browser-only, spoofable, and unverifiable server-side: the
    // raw client payload is forwarded to the normalizer unchanged (the one
    // parser, C1), but the confidence ceiling is held strictly below a verified
    // Fingerprint Pro result so the analyzer caps its influence (D1 / T-204).
    out->raw_payload = input.raw_payload;
    out->confidence_ceiling = k_thumbmark_confidence_ceiling;
    out->pro_verified = false;
    return true;
}

}  // namespace fingerprint
}  // namespace url_shortener
