#include "url_shortener/admin/commands/audit_commands.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/commands/json_scan.hpp"
#include "url_shortener/core/utils.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/i_admin_audit_repository.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

using commands::ArgSpec;
using commands::ArgType;
using commands::CommandErrorCode;
using commands::CommandResult;

///< Inclusive upper bound on an accepted `from`/`to` epoch (mirrors the HTTP
///< layer's `k_admin_max_epoch_seconds`), so span arithmetic never overflows.
constexpr long long k_max_epoch_seconds = 4'000'000'000LL;

///< Maximum `limit`/page size (contract C3).
constexpr long long k_max_limit = 500;

///< Byte cap on each exact-match string filter (defense in depth; the row was
///< already 128-byte capped at write time).
constexpr std::size_t k_filter_max = 128;

///< Output cap applied to every projected string as defense in depth; the
///< stored value was already sanitized/capped (128 bytes) at write time.
constexpr std::size_t k_output_cap = 256;

///< Maximum `fields` names emitted per row (bounds a hostile/oversized
///< metadata array).
constexpr std::size_t k_max_fields = 64;

/**
 * @brief Whether @p name is a legal command argument-name token
 * (`[a-z][a-z0-9_]*`), matching the args-builder grammar.
 * @param name The candidate token (a decoded `metadata_json.fields` entry).
 * @return `true` when @p name is a valid argument name; `false` otherwise.
 */
bool isArgNameToken(const std::string& name)
{
    if (name.empty() || name.front() < 'a' || name.front() > 'z') {
        return false;
    }
    for (char c : name) {
        const bool ok =
            (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Output-caps a projected string to @ref k_output_cap bytes.
 * @param value The stored (already-sanitized) value.
 * @return @p value truncated to the cap when longer; unchanged otherwise.
 */
std::string capped(const std::string& value)
{
    if (value.size() <= k_output_cap) {
        return value;
    }
    return value.substr(0, k_output_cap);
}

/**
 * @brief Extracts the argument-NAME list from a row's `metadata_json.fields`.
 *
 * Absent or malformed metadata (not an object, no `fields` array, a non-string
 * element, or a non-token name) yields an empty list — the raw JSON is **never**
 * surfaced. Only valid argument-name tokens are kept (T-197), bounded at
 * @ref k_max_fields.
 * @param metadata The row's optional `metadata_json`.
 * @return The validated field-name tokens (possibly empty).
 */
std::vector<std::string> fieldNames(
    const std::optional<std::string>& metadata)
{
    std::vector<std::string> names;
    if (!metadata.has_value() || metadata->empty()) {
        return names;
    }
    const commands::scan_result obj = commands::scan_object(*metadata);
    if (!obj.ok) {
        return names;
    }
    const commands::json_member* fields =
        commands::find_member(obj.members, "fields");
    if (fields == nullptr || fields->kind != commands::json_kind::array) {
        return names;
    }
    const commands::array_scan_result arr =
        commands::scan_array(fields->raw);
    if (!arr.ok) {
        return names;
    }
    for (const commands::json_element& element : arr.elements) {
        if (names.size() >= k_max_fields) {
            break;
        }
        if (element.kind != commands::json_kind::string) {
            continue;
        }
        const std::optional<std::string> name =
            commands::decode_json_string(element.raw);
        if (name.has_value() && isArgNameToken(*name)) {
            names.push_back(*name);
        }
    }
    return names;
}

/**
 * @brief Serializes one row into the privacy-reduced `AuditView` object.
 *
 * Emits exactly `occurred_at`, `console_user`, `transport`, `action`,
 * `target_type?`, `target_id?`, `result`, `request_id?`, `fields`, and
 * `source_present`. The `source_ip_hash` value is never emitted (T-193); absent
 * optionals are omitted (never `null`); every string is JSON-escaped and
 * output-capped.
 * @param row The stored audit row.
 * @return The `AuditView` JSON object text.
 */
std::string auditViewJson(const storage::AdminAuditRecord& row)
{
    std::string out = "{\"occurred_at\":";
    out += std::to_string(row.occurred_at);
    out += ",\"console_user\":";
    out += jsonString(capped(row.console_user));
    out += ",\"transport\":";
    out += jsonString(capped(row.transport));
    out += ",\"action\":";
    out += jsonString(capped(row.action));
    if (row.target_type.has_value()) {
        out += ",\"target_type\":";
        out += jsonString(capped(*row.target_type));
    }
    if (!row.target_id.empty()) {
        out += ",\"target_id\":";
        out += jsonString(capped(row.target_id));
    }
    out += ",\"result\":";
    out += jsonString(capped(row.result));
    if (row.request_id.has_value()) {
        out += ",\"request_id\":";
        out += jsonString(capped(*row.request_id));
    }
    out += ",\"fields\":[";
    bool first = true;
    for (const std::string& name : fieldNames(row.metadata_json)) {
        if (!first) {
            out += ",";
        }
        first = false;
        out += jsonString(name);
    }
    out += "]";
    out += ",\"source_present\":";
    out += row.source_ip_hash.has_value() ? "true" : "false";
    out += "}";
    return out;
}

/**
 * @brief Builds a value-free failed `CommandResult`.
 * @param code The command error code.
 * @param message Fixed, value-free message.
 * @return A failed `CommandResult`.
 */
CommandResult fail(CommandErrorCode code, std::string message)
{
    CommandResult r;
    r.error = commands::make_error(code, std::move(message));
    return r;
}

/**
 * @brief Clamps a non-negative integer argument into `[0, max]`.
 * @param value The parsed value (defaulted by the caller).
 * @param max Inclusive upper bound.
 * @return @p value clamped into range.
 */
long long clampNonNeg(long long value, long long max)
{
    if (value < 0) {
        return 0;
    }
    if (value > max) {
        return max;
    }
    return value;
}

}  // namespace

commands::CommandDescriptor makeAuditListDescriptor(
    storage::IAdminAuditRepository& repo)
{
    commands::CommandDescriptor d;
    d.name = "audit.list";
    d.summary = "List admin audit-log rows (Admin-only, newest-first).";
    // Admin-only: the trail is auth-adjacent security-operations data (T-192).
    d.permission = commands::Permission::manage_users;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = false;

    ArgSpec from;
    from.name = "from";
    from.type = ArgType::integer;
    from.min = 0;
    from.max = k_max_epoch_seconds;
    ArgSpec to;
    to.name = "to";
    to.type = ArgType::integer;
    to.min = 0;
    to.max = k_max_epoch_seconds;
    ArgSpec user;
    user.name = "user";
    user.type = ArgType::string;
    user.max_length = k_filter_max;
    ArgSpec action;
    action.name = "action";
    action.type = ArgType::string;
    action.max_length = k_filter_max;
    ArgSpec result;
    result.name = "result";
    result.type = ArgType::string;
    result.max_length = k_filter_max;
    ArgSpec target_type;
    target_type.name = "target_type";
    target_type.type = ArgType::string;
    target_type.max_length = k_filter_max;
    ArgSpec target_id;
    target_id.name = "target_id";
    target_id.type = ArgType::string;
    target_id.max_length = k_filter_max;
    ArgSpec offset;
    offset.name = "offset";
    offset.type = ArgType::integer;
    offset.min = 0;
    offset.max = 1000000;
    ArgSpec limit;
    limit.name = "limit";
    limit.type = ArgType::integer;
    limit.min = 1;
    limit.max = k_max_limit;
    d.args = {from,   to,         result,    user,  action,
              target_type, target_id, offset, limit};

    storage::IAdminAuditRepository* repository = &repo;
    d.handler = [repository](commands::CommandContext&,
                             const commands::ArgsView& view) -> CommandResult
    {
        storage::AdminAuditQuery query;
        if (const std::optional<long long> v = view.get_int("from")) {
            query.from = *v;
        }
        if (const std::optional<long long> v = view.get_int("to")) {
            query.to = *v;
        }
        if (const std::optional<std::string> v = view.get_string("user")) {
            query.user = *v;
        }
        if (const std::optional<std::string> v = view.get_string("action")) {
            query.action = *v;
        }
        if (const std::optional<std::string> v = view.get_string("result")) {
            query.result = *v;
        }
        if (const std::optional<std::string> v =
                view.get_string("target_type"))
        {
            query.target_type = *v;
        }
        if (const std::optional<std::string> v =
                view.get_string("target_id"))
        {
            query.target_id = *v;
        }
        query.offset = static_cast<std::size_t>(
            clampNonNeg(view.get_int("offset").value_or(0), 1000000));
        query.limit = static_cast<std::size_t>(
            clampNonNeg(view.get_int("limit").value_or(50), k_max_limit));
        if (query.limit == 0) {
            query.limit = 50;
        }

        storage::AdminAuditPage page;
        std::string error;
        if (!repository->query(query, &page, &error)) {
            // Value-free: the repository error text is never surfaced.
            return fail(CommandErrorCode::internal, "audit query failed");
        }

        std::string items = "[";
        bool first = true;
        for (const storage::AdminAuditRecord& row : page.items) {
            if (!first) {
                items += ",";
            }
            first = false;
            items += auditViewJson(row);
        }
        items += "]";

        CommandResult r;
        r.result_json = "{\"items\":" + items
            + ",\"total\":" + std::to_string(page.total) + "}";
        return r;
    };
    return d;
}

}  // namespace admin
}  // namespace url_shortener
