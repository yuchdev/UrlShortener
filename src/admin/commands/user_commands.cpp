#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "url_shortener/admin/commands/user_commands.hpp"

#include <openssl/crypto.h>

#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/core/utils.hpp"
#include "url_shortener/security/access_guard.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/security/user_credentials.hpp"
#include "url_shortener/security/user_management_service.hpp"
#include "url_shortener/security/username_grammar.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

using commands::ArgSpec;
using commands::ArgType;
using commands::CommandError;
using commands::CommandErrorCode;
using commands::CommandResult;

///< Minimum accepted console password length in bytes (T-189); the maximum is
///< the `password` ArgSpec's `max_length` of 1024 (bounds PBKDF2 CPU).
constexpr std::size_t k_min_password = 12;

///< Maximum accepted console password length in bytes (T-189).
constexpr std::size_t k_max_password = 1024;

/**
 * @brief Zeroises a plaintext secret in place when it goes out of scope
 * (T-188).
 */
class SecretScrubber
{
public:
    explicit SecretScrubber(std::string& secret)
        : secret_(secret)
    {
    }
    ~SecretScrubber()
    {
        if (!secret_.empty()) {
            OPENSSL_cleanse(&secret_[0], secret_.size());
        }
    }
    SecretScrubber(const SecretScrubber&) = delete;
    SecretScrubber& operator=(const SecretScrubber&) = delete;

private:
    std::string& secret_;
};

/**
 * @brief The admin-API role vocabulary for a control set
 * (`admin`\|`read-only`).
 * @param role The control set to render.
 * @return `"admin"` for `Admin`, `"read-only"` for `User`.
 */
std::string roleString(ControlSet role)
{
    return role == ControlSet::Admin ? "admin" : "read-only";
}

/**
 * @brief Maps the wire role token onto a control set (strict two-value enum,
 * T-196).
 * @param wire The validated enum value (`admin` or `read-only`).
 * @return The control set, or `std::nullopt` for any other value (never
 * defaults to Admin).
 */
std::optional<ControlSet> parseRole(const std::string& wire)
{
    if (wire == "admin") {
        return ControlSet::Admin;
    }
    if (wire == "read-only") {
        return ControlSet::User;
    }
    return std::nullopt;
}

/**
 * @brief Serializes a user-summary `{username, role, status, created_at,
 * last_login_at?}` — never a hash, the opaque id, or any credential material.
 * @param user The post-change credential record.
 * @return The user-summary JSON object text.
 */
std::string userSummaryJson(const UserCredentials& user)
{
    std::string out = "{\"username\":";
    out += jsonString(user.username);
    out += ",\"role\":";
    out += jsonString(roleString(user.controlSet));
    out += ",\"status\":";
    out += jsonString(user.isActive ? "active" : "disabled");
    out += ",\"created_at\":";
    out += jsonString(formatTimestamp(user.createdAt));
    if (user.lastLoginAt.has_value()) {
        out += ",\"last_login_at\":";
        out += jsonString(formatTimestamp(*user.lastLoginAt));
    }
    out += "}";
    return out;
}

/**
 * @brief Builds a value-free `CommandResult` failure.
 * @param code The command error code.
 * @param message Fixed, value-free message (field name only, never a value).
 * @return A failed `CommandResult` carrying @p code / @p message.
 */
CommandResult fail(CommandErrorCode code, std::string message)
{
    CommandResult r;
    r.error = commands::make_error(code, std::move(message));
    return r;
}

/**
 * @brief Maps an expected @ref UserManagementError onto a value-free
 * `CommandResult` (the handler never lets it escape, so it is not mapped to
 * `internal`).
 * @param e The service failure.
 * @return A failed `CommandResult` with the mapped code and a fixed message.
 */
CommandResult mapServiceError(const UserManagementError& e)
{
    switch (e.kind()) {
        case UserManagementErrorKind::not_found:
            return fail(CommandErrorCode::not_found, "user not found");
        case UserManagementErrorKind::conflict:
            // The only 409 conflict code in the closed command vocabulary.
            return fail(CommandErrorCode::slug_conflict,
                        "username already exists");
        case UserManagementErrorKind::last_admin:
            return fail(CommandErrorCode::invalid_field,
                        "cannot disable or demote the last active admin");
        case UserManagementErrorKind::weak_password:
            return fail(CommandErrorCode::invalid_field, "password");
    }
    return fail(CommandErrorCode::internal, "internal error");
}

/**
 * @brief Resolves the caller's access guard from its control set.
 * @param ctx The command context whose caller control set is read.
 * @return A guard that permits user management iff the caller is Admin.
 */
AccessGuard guardFor(const commands::CommandContext& ctx)
{
    return AccessGuard(ctx.caller.control_set);
}

/**
 * @brief Validates and lower-cases a username argument (canonical grammar,
 * T-191).
 * @param view The validated argument view.
 * @param[out] out Receives the normalized lower-case username on success.
 * @return `true` when present and canonical; `false` otherwise.
 */
bool normalizedUsernameArg(const commands::ArgsView& view, std::string* out)
{
    const std::optional<std::string> raw = view.get_string("username");
    if (!raw.has_value()) {
        return false;
    }
    std::optional<std::string> normalized = security::normalizeUsername(*raw);
    if (!normalized.has_value()) {
        return false;
    }
    *out = std::move(*normalized);
    return true;
}

}  // namespace

commands::CommandDescriptor makeUserListDescriptor(
    UserManagementService& service)
{
    commands::CommandDescriptor d;
    d.name = "user.list";
    d.summary = "List console users with paging.";
    d.permission = commands::Permission::manage_users;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = false;

    ArgSpec offset;
    offset.name = "offset";
    offset.type = ArgType::integer;
    offset.min = 0;
    offset.max = 1000000;
    ArgSpec limit;
    limit.name = "limit";
    limit.type = ArgType::integer;
    limit.min = 1;
    limit.max = 500;
    ArgSpec sort;
    sort.name = "sort";
    sort.type = ArgType::enumeration;
    sort.enum_values = {"username", "created_at"};
    ArgSpec order;
    order.name = "order";
    order.type = ArgType::enumeration;
    order.enum_values = {"asc", "desc"};
    d.args = {offset, limit, sort, order};

    UserManagementService* svc = &service;
    d.handler = [svc](commands::CommandContext& ctx,
                      const commands::ArgsView& view) -> CommandResult
    {
        std::vector<UserCredentials> users = svc->listUsers(guardFor(ctx));

        const std::string sort_by =
            view.get_string("sort").value_or("created_at");
        const std::string order = view.get_string("order").value_or("asc");
        std::stable_sort(users.begin(),
                         users.end(),
                         [&](const UserCredentials& a, const UserCredentials& b)
                         {
                             if (sort_by == "username") {
                                 return a.username < b.username;
                             }
                             return a.createdAt < b.createdAt;
                         });
        if (order == "desc") {
            std::reverse(users.begin(), users.end());
        }

        const long long total = static_cast<long long>(users.size());
        long long offset_v = view.get_int("offset").value_or(0);
        long long limit_v = view.get_int("limit").value_or(50);
        if (offset_v < 0) {
            offset_v = 0;
        }
        if (limit_v < 1) {
            limit_v = 50;
        }

        std::string items = "[";
        bool first = true;
        for (long long i = offset_v; i < total && i < offset_v + limit_v; ++i) {
            if (!first) {
                items += ",";
            }
            first = false;
            items += userSummaryJson(users[static_cast<std::size_t>(i)]);
        }
        items += "]";

        CommandResult r;
        r.result_json = "{\"items\":" + items + ",\"offset\":"
            + std::to_string(offset_v) + ",\"limit\":" + std::to_string(limit_v)
            + ",\"total\":" + std::to_string(total) + "}";
        return r;
    };
    return d;
}

commands::CommandDescriptor makeUserCreateDescriptor(
    UserManagementService& service)
{
    commands::CommandDescriptor d;
    d.name = "user.create";
    d.summary = "Create a console user.";
    d.permission = commands::Permission::manage_users;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = true;

    ArgSpec username;
    username.name = "username";
    username.type = ArgType::string;
    username.required = true;
    username.max_length = 64;
    ArgSpec password;
    password.name = "password";
    password.type = ArgType::string;
    password.required = true;
    password.secret = true;
    password.max_length = k_max_password;
    ArgSpec role;
    role.name = "role";
    role.type = ArgType::enumeration;
    role.required = true;
    role.enum_values = {"admin", "read-only"};
    d.args = {username, password, role};

    UserManagementService* svc = &service;
    d.handler = [svc](commands::CommandContext& ctx,
                      const commands::ArgsView& view) -> CommandResult
    {
        std::string user;
        if (!normalizedUsernameArg(view, &user)) {
            return fail(CommandErrorCode::invalid_field, "username");
        }
        std::string password = view.get_string("password").value_or("");
        SecretScrubber scrub(password);
        if (password.size() < k_min_password
            || password.size() > k_max_password)
        {
            return fail(CommandErrorCode::invalid_field, "password");
        }
        const std::optional<ControlSet> role_cs =
            parseRole(view.get_string("role").value_or(""));
        if (!role_cs.has_value()) {
            return fail(CommandErrorCode::invalid_field, "role");
        }
        try {
            const UserCredentials created =
                svc->createUser(guardFor(ctx), user, password, *role_cs);
            CommandResult r;
            r.audit_target = created.id;  // opaque id (T-203)
            r.result_json = userSummaryJson(created);
            return r;
        } catch (const UserManagementError& e) {
            return mapServiceError(e);
        }
    };
    return d;
}

/**
 * @brief Shared factory for the single-user, username-only mutating commands
 * (`user.disable` / `user.enable`): one `username` arg, delegate, map errors.
 * @param service The service; borrowed.
 * @param name The command name.
 * @param summary The one-line summary.
 * @param op The service operation to invoke (disable or enable).
 * @return The descriptor.
 */
static commands::CommandDescriptor makeSingleUserDescriptor(
    UserManagementService& service,
    std::string name,
    std::string summary,
    UserCredentials (UserManagementService::*op)(const AccessGuard&,
                                                 const std::string&))
{
    commands::CommandDescriptor d;
    d.name = std::move(name);
    d.summary = std::move(summary);
    d.permission = commands::Permission::manage_users;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = true;

    ArgSpec username;
    username.name = "username";
    username.type = ArgType::string;
    username.required = true;
    username.max_length = 64;
    d.args = {username};

    UserManagementService* svc = &service;
    d.handler = [svc, op](commands::CommandContext& ctx,
                          const commands::ArgsView& view) -> CommandResult
    {
        std::string user;
        if (!normalizedUsernameArg(view, &user)) {
            return fail(CommandErrorCode::invalid_field, "username");
        }
        try {
            const UserCredentials rec = (svc->*op)(guardFor(ctx), user);
            CommandResult r;
            r.audit_target = rec.id;  // opaque id (T-203)
            r.result_json = userSummaryJson(rec);
            return r;
        } catch (const UserManagementError& e) {
            return mapServiceError(e);
        }
    };
    return d;
}

commands::CommandDescriptor makeUserDisableDescriptor(
    UserManagementService& service)
{
    return makeSingleUserDescriptor(service,
                                    "user.disable",
                                    "Disable a console user.",
                                    &UserManagementService::deactivateUser);
}

commands::CommandDescriptor makeUserEnableDescriptor(
    UserManagementService& service)
{
    return makeSingleUserDescriptor(service,
                                    "user.enable",
                                    "Re-enable a disabled console user.",
                                    &UserManagementService::enableUser);
}

commands::CommandDescriptor makeUserResetPasswordDescriptor(
    UserManagementService& service)
{
    commands::CommandDescriptor d;
    d.name = "user.reset_password";
    d.summary = "Reset a console user's password.";
    d.permission = commands::Permission::manage_users;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = true;

    ArgSpec username;
    username.name = "username";
    username.type = ArgType::string;
    username.required = true;
    username.max_length = 64;
    ArgSpec password;
    password.name = "password";
    password.type = ArgType::string;
    password.required = true;
    password.secret = true;
    password.max_length = k_max_password;
    d.args = {username, password};

    UserManagementService* svc = &service;
    d.handler = [svc](commands::CommandContext& ctx,
                      const commands::ArgsView& view) -> CommandResult
    {
        std::string user;
        if (!normalizedUsernameArg(view, &user)) {
            return fail(CommandErrorCode::invalid_field, "username");
        }
        std::string password = view.get_string("password").value_or("");
        SecretScrubber scrub(password);
        if (password.size() < k_min_password
            || password.size() > k_max_password)
        {
            return fail(CommandErrorCode::invalid_field, "password");
        }
        try {
            const UserCredentials rec =
                svc->resetPassword(guardFor(ctx), user, password);
            CommandResult r;
            r.audit_target = rec.id;  // opaque id (T-203)
            r.result_json = userSummaryJson(rec);
            return r;
        } catch (const UserManagementError& e) {
            return mapServiceError(e);
        }
    };
    return d;
}

commands::CommandDescriptor makeUserSetRoleDescriptor(
    UserManagementService& service)
{
    commands::CommandDescriptor d;
    d.name = "user.set_role";
    d.summary = "Change a console user's role.";
    d.permission = commands::Permission::manage_users;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = true;

    ArgSpec username;
    username.name = "username";
    username.type = ArgType::string;
    username.required = true;
    username.max_length = 64;
    ArgSpec role;
    role.name = "role";
    role.type = ArgType::enumeration;
    role.required = true;
    role.enum_values = {"admin", "read-only"};
    d.args = {username, role};

    UserManagementService* svc = &service;
    d.handler = [svc](commands::CommandContext& ctx,
                      const commands::ArgsView& view) -> CommandResult
    {
        std::string user;
        if (!normalizedUsernameArg(view, &user)) {
            return fail(CommandErrorCode::invalid_field, "username");
        }
        const std::optional<ControlSet> role_cs =
            parseRole(view.get_string("role").value_or(""));
        if (!role_cs.has_value()) {
            return fail(CommandErrorCode::invalid_field, "role");
        }
        try {
            const UserCredentials rec =
                svc->setUserRole(guardFor(ctx), user, *role_cs);
            CommandResult r;
            r.audit_target = rec.id;  // opaque id (T-203)
            r.result_json = userSummaryJson(rec);
            return r;
        } catch (const UserManagementError& e) {
            return mapServiceError(e);
        }
    };
    return d;
}

}  // namespace admin
}  // namespace url_shortener
