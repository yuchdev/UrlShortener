#include <cstddef>

#include "url_shortener/security/username_grammar.hpp"

namespace url_shortener::security
{

namespace
{

///< Minimum canonical username length in bytes (first byte + at least two
///< more).
constexpr std::size_t k_min_username = 3;

///< Maximum canonical username length in bytes.
constexpr std::size_t k_max_username = 64;

/**
 * @brief Whether a byte is a lower-case ASCII letter or digit.
 * @param c The byte to test.
 * @return `true` for `[a-z0-9]`.
 */
bool isLowerAlnum(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

/**
 * @brief Whether a byte is a legal non-leading username byte.
 * @param c The byte to test.
 * @return `true` for `[a-z0-9._-]`.
 */
bool isTailByte(unsigned char c)
{
    return isLowerAlnum(c) || c == '.' || c == '_' || c == '-';
}

}  // namespace

bool isCanonicalUsername(std::string_view username)
{
    if (username.size() < k_min_username || username.size() > k_max_username) {
        return false;
    }
    if (!isLowerAlnum(static_cast<unsigned char>(username.front()))) {
        return false;
    }
    for (std::size_t i = 1; i < username.size(); ++i) {
        if (!isTailByte(static_cast<unsigned char>(username[i]))) {
            return false;
        }
    }
    return true;
}

bool isReservedUsername(std::string_view username)
{
    return username == "enable" || username == "disable"
        || username == "reset-password";
}

std::optional<std::string> normalizeUsername(std::string_view raw)
{
    std::string lowered;
    lowered.reserve(raw.size());
    for (const char ch : raw) {
        const unsigned char byte = static_cast<unsigned char>(ch);
        if (byte >= 'A' && byte <= 'Z') {
            lowered.push_back(static_cast<char>(byte - 'A' + 'a'));
        }
        else {
            lowered.push_back(ch);
        }
    }
    if (isReservedUsername(lowered) || !isCanonicalUsername(lowered)) {
        return std::nullopt;
    }
    return lowered;
}

}  // namespace url_shortener::security
