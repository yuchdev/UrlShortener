#include <algorithm>
#include <cctype>
#include <cstddef>

#include "url_shortener/analytics/click_event_sanitizer.hpp"

namespace url_shortener::analytics
{

std::string ClickEventSanitizer::SanitizeReferrer(
    const std::string& input, const SanitizationLimits& limits)
{
    std::string reduced = ReduceReferrer(input);
    if (reduced.size() > limits.max_referrer_bytes) {
        reduced.resize(limits.max_referrer_bytes);
    }
    return reduced;
}

std::string ClickEventSanitizer::SanitizeUserAgent(
    const std::string& input, const SanitizationLimits& limits)
{
    return SanitizeCommon(input, limits.max_user_agent_bytes);
}

std::string ClickEventSanitizer::SanitizeDomain(
    const std::string& input, const SanitizationLimits& limits)
{
    return SanitizeCommon(input, limits.max_domain_bytes);
}

bool ClickEventSanitizer::ValidateLimits(const SanitizationLimits& limits)
{
    return limits.max_referrer_bytes > 0 && limits.max_user_agent_bytes > 0
        && limits.max_domain_bytes > 0;
}

std::string ClickEventSanitizer::StripControl(const std::string& input)
{
    std::string filtered;
    filtered.reserve(input.size());
    // Walk the input as UTF-8 so a well-formed multi-byte sequence (whose
    // continuation bytes legitimately fall in 0x80..0xBF) is kept verbatim,
    // while C0/DEL and lone/invalid 0x80..0x9F bytes are dropped (Task 04.0
    // carry-over: strip C1-range bytes without corrupting UTF-8 text).
    const std::size_t n = input.size();
    for (std::size_t i = 0; i < n;) {
        const unsigned char ch = static_cast<unsigned char>(input[i]);
        if (ch < 0x80) {
            // ASCII: drop C0 controls (< 0x20) and DEL (0x7F), keep the rest.
            if (ch >= 0x20 && ch != 0x7F) {
                filtered.push_back(static_cast<char>(ch));
            }
            ++i;
            continue;
        }
        // Determine the expected length of a UTF-8 sequence led by `ch`.
        std::size_t seq_len = 0;
        if (ch >= 0xC2 && ch <= 0xDF) {
            seq_len = 2;
        }
        else if (ch >= 0xE0 && ch <= 0xEF) {
            seq_len = 3;
        }
        else if (ch >= 0xF0 && ch <= 0xF4) {
            seq_len = 4;
        }
        // A valid sequence needs `seq_len - 1` continuation bytes (0x80..0xBF).
        bool valid_sequence = seq_len >= 2 && i + seq_len <= n;
        for (std::size_t k = 1; valid_sequence && k < seq_len; ++k) {
            const unsigned char cont = static_cast<unsigned char>(input[i + k]);
            if (cont < 0x80 || cont > 0xBF) {
                valid_sequence = false;
            }
        }
        if (valid_sequence) {
            // Keep the whole well-formed sequence verbatim (its continuation
            // bytes in 0x80..0x9F are legitimate text, not C1 controls).
            filtered.append(input, i, seq_len);
            i += seq_len;
            continue;
        }
        // Not part of a valid multi-byte sequence. Drop a lone C1-range byte
        // (0x80..0x9F); leave any other malformed high byte as-is (narrow
        // change, current behaviour preserved for 0xA0..0xFF).
        if (!(ch >= 0x80 && ch <= 0x9F)) {
            filtered.push_back(static_cast<char>(ch));
        }
        ++i;
    }

    const auto first =
        std::find_if_not(filtered.begin(),
                         filtered.end(),
                         [](unsigned char c) { return std::isspace(c) != 0; });
    const auto last =
        std::find_if_not(filtered.rbegin(),
                         filtered.rend(),
                         [](unsigned char c) { return std::isspace(c) != 0; })
            .base();
    return (first < last) ? std::string(first, last) : std::string();
}

std::string ClickEventSanitizer::ReduceReferrer(const std::string& input)
{
    // Origin-only reduction (threat model T-160, Task 04.0 ruling c): the only
    // thing ever kept is `scheme://host[:port]` for an absolute http(s) URL.
    // The PATH is dropped as well as the query/fragment/userinfo, because a
    // path can itself carry a secret (a password-reset or signed-URL token such
    // as
    // `/reset/<token>`). Anything that is not an absolute http(s) URL with a
    // non-empty host (scheme-less tokens, `android-app://`, `about:blank`,
    // `data:`, bare words) is dropped to the empty string, which every output
    // surface already treats as "direct / none". Linear, allocation-conscious
    // and non-throwing: it runs in the redirect path's best-effort analytics
    // hook at ingest and again on every referrer output surface.

    // 1. Remove control bytes AND all ASCII whitespace up front, then parse the
    //    clean token. A real http(s) URL carries no interior whitespace, so
    //    stripping it (rather than rejecting) is safe and forgiving.
    std::string value;
    value.reserve(input.size());
    for (unsigned char ch : input) {
        // Drop everything <= 0x20 (control bytes and space) and DEL.
        if (ch > 0x20 && ch != 0x7F) {
            value.push_back(static_cast<char>(ch));
        }
    }

    const auto to_lower_ascii = [](std::string& text)
    {
        for (char& c : text) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
    };

    // 2. Split off the scheme at "://" and keep only http/https (lower-cased).
    const std::size_t sep = value.find("://");
    if (sep == std::string::npos || sep == 0) {
        return std::string();  // not an absolute URL -> dropped
    }
    std::string scheme = value.substr(0, sep);
    to_lower_ascii(scheme);
    if (scheme != "http" && scheme != "https") {
        return std::string();  // only http/https are kept
    }

    // 3. The authority runs from just after "://" to the first '/', '?' or '#'
    //    (or end of string); everything after it (the path/query/fragment) is
    //    discarded.
    const std::size_t authority_begin = sep + 3;
    std::size_t authority_end = value.find_first_of("/?#", authority_begin);
    if (authority_end == std::string::npos) {
        authority_end = value.size();
    }
    std::string authority =
        value.substr(authority_begin, authority_end - authority_begin);

    // 4. Drop any userinfo: everything up to and including the LAST '@' in the
    //    authority, so `a:b@c@host` keeps only `host` (an '@' in the path can
    //    no longer appear here, the path was already removed).
    const std::size_t at = authority.rfind('@');
    if (at != std::string::npos) {
        authority = authority.substr(at + 1);
    }
    if (authority.empty()) {
        return std::string();  // no host
    }

    // 5. Split host[:port], handling an IPv6 literal in brackets
    //    (`[::1]:8080`). The port (with its leading ':') is kept verbatim; a
    //    default port is left as given.
    std::string host;
    std::string port;  // includes the leading ':' when present
    if (authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close == std::string::npos || close == 1) {
            return std::string();  // unterminated / empty IPv6 literal
        }
        host = authority.substr(0, close + 1);  // "[....]"
        const std::string rest = authority.substr(close + 1);
        if (!rest.empty()) {
            if (rest.front() != ':') {
                return std::string();  // junk after the IPv6 literal
            }
            port = rest;
        }
    }
    else {
        const std::size_t colon = authority.find(':');
        if (colon == std::string::npos) {
            host = authority;
        }
        else {
            host = authority.substr(0, colon);
            port = authority.substr(colon);
        }
    }

    // 6. Validate the host: non-empty, no stray brackets, and at least one
    //    non-dot byte (so `.`/`...` alone is rejected). IDN/punycode hosts are
    //    left as received (only ASCII letters are lower-cased; non-ASCII UTF-8
    //    bytes are preserved). A single trailing dot is allowed.
    if (host.empty() || host.find_first_of("[]") != std::string::npos) {
        // Brackets only ever belong to the IPv6 branch handled above.
        if (!(host.size() >= 2 && host.front() == '[' && host.back() == ']')) {
            return std::string();
        }
    }
    bool has_non_dot = false;
    for (char c : host) {
        if (c != '.') {
            has_non_dot = true;
            break;
        }
    }
    if (!has_non_dot) {
        return std::string();
    }
    to_lower_ascii(host);

    // 7. Validate the port: ':' followed by one or more digits only.
    if (!port.empty()) {
        if (port.size() == 1) {
            return std::string();  // bare ':' with no digits
        }
        for (std::size_t i = 1; i < port.size(); ++i) {
            if (port[i] < '0' || port[i] > '9') {
                return std::string();
            }
        }
    }

    return scheme + "://" + host + port;
}

std::string ClickEventSanitizer::SanitizeCommon(const std::string& input,
                                                std::size_t max_bytes)
{
    std::string trimmed = StripControl(input);
    if (trimmed.size() > max_bytes) {
        trimmed.resize(max_bytes);
    }
    return trimmed;
}

}  // namespace url_shortener::analytics
