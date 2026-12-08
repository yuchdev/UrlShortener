#pragma once

#include <string>

#include "url_shortener/storage/admin_audit_record.hpp"

namespace url_shortener::storage
{

///< Maximum stored length of an attacker-influenceable short audit field
///< (`console_user`, `target_id`, `action`, `result`, `transport`,
///< `source_ip_hash`, `request_id`) after control-byte stripping. Caps
///< storage-DoS and attacker-chosen bloat in the trail (CWE-770/T-144); the
///< arg/transport layers bound these upstream, this is the central backstop no
///< caller can bypass.
inline constexpr std::size_t k_admin_audit_field_cap = 128;

///< Maximum stored length of `metadata_json` (a small, writer-built JSON
///< object).
inline constexpr std::size_t k_admin_audit_metadata_cap = 1024;

/**
 * @brief Truncates @p value to at most @p max bytes, marking a truncation.
 *
 * A value longer than @p max is cut to `max-3` bytes plus a `"..."` marker so
 * the stored field is both bounded and visibly truncated. Never splits beyond a
 * byte boundary (the marker is ASCII); callers strip control bytes first.
 * @param value The field value (already control-byte-stripped).
 * @param max The inclusive byte cap (must be `>= 4`).
 * @return @p value unchanged when within @p max, else the marked truncation.
 */
inline std::string capField(const std::string& value, std::size_t max)
{
    if (value.size() <= max) {
        return value;
    }
    return value.substr(0, max - 3) + "...";
}

/**
 * @brief Removes C0/C1/DEL control bytes from an audit field value.
 *
 * Audit rows are written to a durable trail and echoed to logs on a write
 * failure; a CR/LF or other control byte in `action`/`target_id`/`console_user`
 * could forge a log line (CWE-117) or corrupt a JSON row. This strips every
 * byte in `0x00-0x1F`, `0x7F`, and `0x80-0x9F` (C1), preserving all other bytes
 * and the overall ordering. It does not truncate (length bounds are applied by
 * the command registry / arg layer upstream).
 *
 * @param value The raw field value.
 * @return @p value with every control byte removed.
 */
inline std::string stripControlBytes(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (const unsigned char byte : value) {
        const bool is_control =
            byte < 0x20 || byte == 0x7F || (byte >= 0x80 && byte <= 0x9F);
        if (!is_control) {
            out.push_back(static_cast<char>(byte));
        }
    }
    return out;
}

/**
 * @brief Returns a copy of @p record with every stored string field
 * control-byte-stripped (see @ref stripControlBytes).
 *
 * Applied by every adapter's `append` as defense in depth so no control byte
 * can reach a stored field regardless of the caller. The optional fields are
 * stripped only when present (a disengaged optional stays disengaged).
 *
 * @param record The record to sanitize.
 * @return A sanitized copy safe to store and to echo to a log.
 */
inline AdminAuditRecord sanitizeAuditRecord(const AdminAuditRecord& record)
{
    AdminAuditRecord out = record;
    out.id = capField(stripControlBytes(out.id), k_admin_audit_field_cap);
    out.console_user =
        capField(stripControlBytes(out.console_user), k_admin_audit_field_cap);
    out.transport =
        capField(stripControlBytes(out.transport), k_admin_audit_field_cap);
    out.action =
        capField(stripControlBytes(out.action), k_admin_audit_field_cap);
    out.target_id =
        capField(stripControlBytes(out.target_id), k_admin_audit_field_cap);
    out.result =
        capField(stripControlBytes(out.result), k_admin_audit_field_cap);
    if (out.target_type) {
        out.target_type = capField(stripControlBytes(*out.target_type),
                                   k_admin_audit_field_cap);
    }
    if (out.source_ip_hash) {
        out.source_ip_hash = capField(stripControlBytes(*out.source_ip_hash),
                                      k_admin_audit_field_cap);
    }
    if (out.request_id) {
        out.request_id = capField(stripControlBytes(*out.request_id),
                                  k_admin_audit_field_cap);
    }
    if (out.metadata_json) {
        out.metadata_json = capField(stripControlBytes(*out.metadata_json),
                                     k_admin_audit_metadata_cap);
    }
    return out;
}

}  // namespace url_shortener::storage
