#include "url_shortener/admin/http/admin_csrf.hpp"

#include <cstddef>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

namespace url_shortener
{
namespace admin
{

std::string deriveCsrfToken(const std::string& key,
                            const std::string& session_id)
{
    // An empty key cannot produce a usable token; the caller fails closed at
    // startup, but defend here too so a misconfiguration never yields a stable
    // guessable value.
    if (key.empty()) {
        return {};
    }

    unsigned int  len = 0;
    unsigned char digest[EVP_MAX_MD_SIZE] = {0};
    HMAC(EVP_sha256(),
         key.data(),
         static_cast<int>(key.size()),
         reinterpret_cast<const unsigned char*>(session_id.data()),
         session_id.size(),
         digest,
         &len);

    static const char* const k_hex = "0123456789abcdef";
    std::string out;
    out.reserve(static_cast<std::size_t>(len) * 2);
    for (unsigned int i = 0; i < len; ++i) {
        out.push_back(k_hex[(digest[i] >> 4) & 0x0F]);
        out.push_back(k_hex[digest[i] & 0x0F]);
    }
    return out;
}

bool verifyCsrfToken(const std::string& key,
                     const std::string& session_id,
                     const std::string& presented)
{
    const std::string expected = deriveCsrfToken(key, session_id);
    // Fail closed: an empty expected token (empty key) never verifies, and a
    // length mismatch short-circuits before the constant-time compare (the
    // lengths themselves are not secret).
    if (expected.empty() || expected.size() != presented.size()) {
        return false;
    }
    // Constant-time compare so a near-miss cannot be used as a byte-by-byte
    // oracle for the expected MAC (threat model T-133/R4, CWE-208).
    return CRYPTO_memcmp(expected.data(), presented.data(), expected.size())
        == 0;
}

}  // namespace admin
}  // namespace url_shortener
