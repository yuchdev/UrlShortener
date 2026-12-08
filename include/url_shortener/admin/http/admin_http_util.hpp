#pragma once

#include <cctype>
#include <chrono>
#include <string_view>

namespace url_shortener
{
namespace admin
{
namespace detail
{

/**
 * @brief Whether a `Content-Type` value selects `application/json`.
 *
 * Drops any `;`-parameters, trims surrounding whitespace, and compares the
 * remaining media type case-insensitively against `application/json`. The one
 * shared implementation behind both the admin auth endpoints (login's defence
 * in depth) and the session middleware's mutating-method check (threat model
 * T-67/T-133b), so a drive-by cross-origin HTML form POST (which cannot set
 * `application/json`) is uniformly refused.
 *
 * @param header The raw `Content-Type` header value (empty when absent).
 * @return `true` when the media type is exactly `application/json` (ignoring
 * parameters/whitespace/case); `false` otherwise, including for an empty value.
 */
inline bool is_application_json(std::string_view header)
{
    const std::size_t semicolon = header.find(';');
    if (semicolon != std::string_view::npos) {
        header = header.substr(0, semicolon);
    }
    while (!header.empty()
           && std::isspace(static_cast<unsigned char>(header.front())) != 0)
    {
        header.remove_prefix(1);
    }
    while (!header.empty()
           && std::isspace(static_cast<unsigned char>(header.back())) != 0)
    {
        header.remove_suffix(1);
    }
    static constexpr std::string_view k_json = "application/json";
    if (header.size() != k_json.size()) {
        return false;
    }
    for (std::size_t i = 0; i < header.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(header[i])) != k_json[i]) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Converts a system-clock time point to whole epoch seconds.
 *
 * The one shared helper behind the admin auth service (audit row timestamps)
 * and the session middleware (idle/absolute "now"), so both layers stamp and
 * compare time identically.
 *
 * @param tp A `std::chrono::system_clock` time point.
 * @return Seconds since the Unix epoch, truncated toward zero.
 */
inline long long to_epoch(std::chrono::system_clock::time_point tp)
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               tp.time_since_epoch())
        .count();
}

}  // namespace detail
}  // namespace admin
}  // namespace url_shortener
