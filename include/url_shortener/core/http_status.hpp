#pragma once

/**
 * @file http_status.hpp
 * @brief Conversion helpers for the project's canonical HTTP status type.
 *
 * `boost::beast::http::status` is the single representation of HTTP status
 * codes in production C++ code (docs/dev/cpp_coding_standard.md, "HTTP status
 * codes"). Interfaces that carry a status as a plain number (response
 * builders, error tables, analytics events) receive it through `toUnsigned`
 * or `toInt` at the point of use; no numeric literal or intermediate status
 * constant is introduced.
 */

// Load the standard-library configuration before checking _LIBCPP_VERSION.
#include <iosfwd>

#ifdef _LIBCPP_VERSION
// Boost's string_view uses std::ostream without including <ostream>.
// libc++ needs the definition before Beast's status header is included.
#include <ostream>
#endif

#include <boost/beast/http/status.hpp>

namespace url_shortener
{

/**
 * @brief Converts a Beast HTTP status to its numeric code.
 *
 * Use this wherever an existing interface needs the status as a number,
 * e.g. `makeResponse(req, config, is_tls, toUnsigned(beast_http::status::not_found), ...)`.
 *
 * @param code Beast status enumerator, e.g. `boost::beast::http::status::ok`.
 * @return The numeric HTTP status code (e.g. 200 for `status::ok`).
 */
constexpr unsigned toUnsigned(boost::beast::http::status code) noexcept
{
    return static_cast<unsigned>(code);
}

/**
 * @brief Converts a Beast HTTP status to its numeric code as a signed integer.
 *
 * Counterpart of `toUnsigned` for interfaces that carry the status as `int`
 * (e.g. `std::optional<int>` filters or SQL integer bindings).
 *
 * @param code Beast status enumerator, e.g. `boost::beast::http::status::ok`.
 * @return The numeric HTTP status code (e.g. 200 for `status::ok`).
 */
constexpr int toInt(boost::beast::http::status code) noexcept
{
    return static_cast<int>(code);
}

}  // namespace url_shortener
