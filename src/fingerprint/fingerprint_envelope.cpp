#include "url_shortener/fingerprint/fingerprint_envelope.hpp"

namespace url_shortener
{
namespace fingerprint
{

std::string to_string(FingerprintProvider provider)
{
    switch (provider) {
        case FingerprintProvider::noop:
            return "noop";
        case FingerprintProvider::thumbmark:
            return "thumbmark";
        case FingerprintProvider::fingerprint_pro:
            return "fingerprint_pro";
    }
    // Unreachable for a valid enumerator; return the safe default label.
    return "noop";
}

bool parse_provider(std::string_view text, FingerprintProvider* out)
{
    if (out == nullptr) {
        return false;
    }
    if (text == "noop") {
        *out = FingerprintProvider::noop;
        return true;
    }
    if (text == "thumbmark") {
        *out = FingerprintProvider::thumbmark;
        return true;
    }
    if (text == "fingerprint_pro") {
        *out = FingerprintProvider::fingerprint_pro;
        return true;
    }
    return false;
}

}  // namespace fingerprint
}  // namespace url_shortener
