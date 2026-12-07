#include "url_shortener/storage/identity_id.hpp"

#include <openssl/rand.h>

namespace url_shortener
{
namespace storage
{

bool isValidIdentityId(std::string_view value)
{
    if (value.size() != 32) {
        return false;
    }
    for (const char c : value) {
        const bool is_digit = (c >= '0' && c <= '9');
        const bool is_lower_hex = (c >= 'a' && c <= 'f');
        if (!is_digit && !is_lower_hex) {
            return false;
        }
    }
    return true;
}

std::string generateIdentityId()
{
    unsigned char bytes[16];
    static const char* const k_hex = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    if (RAND_bytes(bytes, static_cast<int>(sizeof(bytes))) == 1) {
        for (const unsigned char byte : bytes) {
            out.push_back(k_hex[byte >> 4]);
            out.push_back(k_hex[byte & 0x0F]);
        }
    }
    return out;
}

}  // namespace storage
}  // namespace url_shortener
