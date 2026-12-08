#include "url_shortener/fingerprint/providers/fingerprint_pro_provider.hpp"

namespace url_shortener
{
namespace fingerprint
{

FingerprintProProvider::FingerprintProProvider(IFingerprintProClient& client)
    : m_client(client)
{
}

FingerprintProvider FingerprintProProvider::id() const
{
    return FingerprintProvider::fingerprint_pro;
}

bool FingerprintProProvider::produce(const FingerprintProviderInput& input,
                                     ProviderOutcome* out,
                                     std::string* /*error*/) const
{
    if (out == nullptr) {
        return false;
    }
    *out = ProviderOutcome {};
    out->provider = FingerprintProvider::fingerprint_pro;
    out->raw_payload = input.raw_payload;

    // Default to an unverified outcome; a successful verification below raises
    // the trust. A verification transport error never fails the provider — it
    // degrades to unverified identity (treated like the OSS fallback, D1).
    out->confidence_ceiling = k_pro_unverified_confidence_ceiling;
    out->pro_verified = false;

    if (!input.provider_request_id.empty()) {
        FingerprintProVerification verification;
        std::string verify_error;
        if (m_client.verify(
                input.provider_request_id, &verification, &verify_error)
            && verification.verified)
        {
            out->pro_verified = true;
            out->confidence_ceiling = k_pro_verified_confidence_ceiling;
            out->verified_visitor_id = verification.visitor_id;
            out->verified_request_id = verification.request_id;
            out->verified_confidence = verification.confidence;
        }
    }
    return true;
}

}  // namespace fingerprint
}  // namespace url_shortener
