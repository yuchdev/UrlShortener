#include <cctype>
#include <optional>
#include <string>

#include "url_shortener/admin/query/admin_filter_parser.hpp"

#include "admin_query_internal.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

///< Upper bound on every free-text filter value (frontend rule, re-enforced
///< server-side).
constexpr std::size_t k_free_text_max = 128;

///< Upper bound on a hostname filter value (DNS name max, review follow-up
///< item 2).
constexpr std::size_t k_hostname_max = 253;

///< Upper bound on a single DNS label (review follow-up item 2).
constexpr std::size_t k_hostname_label_max = 63;

using internal::find_param;
using internal::invalid;

/**
 * @brief Lower-cases an ASCII string (hostnames are ASCII after the earlier
 * charset check).
 * @param value The validated hostname token.
 * @return @p value with every `A`-`Z` byte mapped to lower case.
 */
std::string to_lower_ascii(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (const char c : value) {
        out.push_back(
            static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

}  // namespace

bool isIdValue(const std::string& value)
{
    if (value.empty() || value.size() > 64) {
        return false;
    }
    for (const char c : value) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
            || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool isFreeTextValue(const std::string& value)
{
    if (value.size() > k_free_text_max) {
        return false;
    }
    for (const char c : value) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7F) {
            return false;  // control byte
        }
    }
    return true;
}

bool isProviderValue(const std::string& value)
{
    if (value.empty() || value.size() > 64) {
        return false;
    }
    for (const char c : value) {
        const bool ok =
            (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool isHostnameValue(const std::string& value)
{
    if (value.empty() || value.size() > k_hostname_max) {
        return false;
    }

    std::size_t label_len = 0;
    char prev = '.';  // so a leading dot or leading hyphen is rejected
    for (std::size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        const bool alnum = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
            || (c >= '0' && c <= '9');
        if (c == '.') {
            if (prev == '.') {
                return false;  // empty label (leading dot or `..`)
            }
            if (prev == '-') {
                return false;  // label must not end with a hyphen
            }
            label_len = 0;
        }
        else if (alnum || c == '-') {
            if (c == '-' && prev == '.') {
                return false;  // label must not start with a hyphen
            }
            if (++label_len > k_hostname_label_max) {
                return false;  // label too long
            }
        }
        else {
            return false;  // any other byte (incl. control / `_` / `%`)
        }
        prev = c;
    }

    // The final byte must end a non-empty, non-hyphen-terminated label.
    return prev != '.' && prev != '-';
}

const std::vector<std::string>& adminFilterNames()
{
    static const std::vector<std::string> k_names = {"short_code",
                                                     "target_domain",
                                                     "status",
                                                     "tag",
                                                     "campaign",
                                                     "q",
                                                     "visitor_profile_id",
                                                     "fingerprint_id",
                                                     "ip_id",
                                                     "referrer_domain",
                                                     "risk_level",
                                                     "status_code",
                                                     "provider"};
    return k_names;
}

const std::optional<std::string>* adminFilterValue(const AdminFilter& filter,
                                                   const std::string& name)
{
    if (name == "short_code") {
        return &filter.short_code;
    }
    if (name == "target_domain") {
        return &filter.target_domain;
    }
    if (name == "status") {
        return &filter.status;
    }
    if (name == "tag") {
        return &filter.tag;
    }
    if (name == "campaign") {
        return &filter.campaign;
    }
    if (name == "q") {
        return &filter.q;
    }
    if (name == "visitor_profile_id") {
        return &filter.visitor_profile_id;
    }
    if (name == "fingerprint_id") {
        return &filter.fingerprint_id;
    }
    if (name == "ip_id") {
        return &filter.ip_id;
    }
    if (name == "referrer_domain") {
        return &filter.referrer_domain;
    }
    if (name == "risk_level") {
        return &filter.risk_level;
    }
    if (name == "status_code") {
        return &filter.status_code;
    }
    if (name == "provider") {
        return &filter.provider;
    }
    return nullptr;
}

namespace
{

/**
 * @brief Whether @p value is 1..3 ASCII digits (the `status_code` filter shape;
 * the command enforces the 100..599 range).
 */
bool is_status_code_value(const std::string& value)
{
    if (value.empty() || value.size() > 3) {
        return false;
    }
    for (const char c : value) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

}  // namespace

bool AdminFilter::parse(const std::vector<http::query_param>& params,
                        const http::BeastRequest& req,
                        const ServerConfig& config,
                        bool is_tls,
                        AdminFilter* out,
                        http::BeastResponse* error)
{
    AdminFilter parsed;

    // id-shaped fields: [A-Za-z0-9_-]{1,64}.
    struct IdField
    {
        const char* name;
        std::optional<std::string> AdminFilter::* member;
    };
    const IdField id_fields[] = {
        {"short_code", &AdminFilter::short_code},
        {"visitor_profile_id", &AdminFilter::visitor_profile_id},
        {"fingerprint_id", &AdminFilter::fingerprint_id},
        {"ip_id", &AdminFilter::ip_id},
    };
    for (const IdField& field : id_fields) {
        if (const std::optional<std::string> raw =
                find_param(params, field.name))
        {
            if (!isIdValue(*raw)) {
                *error = invalid(req,
                                 config,
                                 is_tls,
                                 std::string(field.name) + " is malformed");
                return false;
            }
            parsed.*(field.member) = *raw;
        }
    }

    // hostname-shaped fields: validated as DNS hostnames and normalised to
    // lower case before forwarding (review follow-up item 2).
    struct HostField
    {
        const char* name;
        std::optional<std::string> AdminFilter::* member;
    };
    const HostField host_fields[] = {
        {"target_domain", &AdminFilter::target_domain},
        {"referrer_domain", &AdminFilter::referrer_domain},
    };
    for (const HostField& field : host_fields) {
        if (const std::optional<std::string> raw =
                find_param(params, field.name))
        {
            if (!isHostnameValue(*raw)) {
                *error = invalid(req,
                                 config,
                                 is_tls,
                                 std::string(field.name) + " is malformed");
                return false;
            }
            parsed.*(field.member) = to_lower_ascii(*raw);
        }
    }

    // free-text fields: <= 128 bytes, no control bytes.
    struct TextField
    {
        const char* name;
        std::optional<std::string> AdminFilter::* member;
    };
    const TextField text_fields[] = {
        {"status", &AdminFilter::status},
        {"tag", &AdminFilter::tag},
        {"campaign", &AdminFilter::campaign},
        {"q", &AdminFilter::q},
        {"risk_level", &AdminFilter::risk_level},
    };
    for (const TextField& field : text_fields) {
        if (const std::optional<std::string> raw =
                find_param(params, field.name))
        {
            if (!isFreeTextValue(*raw)) {
                *error = invalid(req,
                                 config,
                                 is_tls,
                                 std::string(field.name) + " is malformed");
                return false;
            }
            parsed.*(field.member) = *raw;
        }
    }

    // status_code: 1..3 ASCII digits (the command enforces 100..599).
    if (const std::optional<std::string> raw =
            find_param(params, "status_code"))
    {
        if (!is_status_code_value(*raw)) {
            *error = invalid(req, config, is_tls, "status_code is malformed");
            return false;
        }
        parsed.status_code = *raw;
    }

    // provider: conservative lower-case token `[a-z0-9_]{1,64}` (the stored
    // providers are an allowlist). An empty value, an over-long value, or any
    // other byte (space, upper case, control) is `400 invalid_request`.
    if (const std::optional<std::string> raw = find_param(params, "provider")) {
        if (!isProviderValue(*raw)) {
            *error = invalid(req, config, is_tls, "provider is malformed");
            return false;
        }
        parsed.provider = *raw;
    }

    *out = std::move(parsed);
    return true;
}

}  // namespace admin
}  // namespace url_shortener
