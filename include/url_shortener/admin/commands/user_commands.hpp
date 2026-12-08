#pragma once

#include "url_shortener/commands/command_descriptor.hpp"

class UserManagementService;

namespace url_shortener
{
namespace admin
{

/**
 * @brief Builds the `user.list` command descriptor (ADR 0004 §6, Task 07.0).
 *
 * `manage_users`, `sync`, non-mutating. Args (closed set, T-196): `offset?`,
 * `limit?`, `sort?` (`username`\|`created_at`), `order?` (`asc`\|`desc`) — the
 * args the admin list adapter emits from the wire `page`/`page_size`/`sort_by`/
 * `sort_direction`. Result `{items:[user-summary],offset,limit,total}` where a
 * user-summary is `{username,role,status,created_at,last_login_at?}` and never
 * carries a password hash, the opaque id, or any credential. Registered
 * **only** into the admin runtime, so it never appears in the public catalog or
 * `command.list` of any other transport.
 * @param service The user-management service the handler delegates to; borrowed
 * by reference and must outlive the registry the descriptor is added to.
 * @return The `user.list` descriptor.
 */
commands::CommandDescriptor makeUserListDescriptor(
    UserManagementService& service);

/**
 * @brief Builds the `user.create` command descriptor (Task 07.0, T-188/T-189/
 * T-191/T-196).
 *
 * `manage_users`, `sync`, mutating. Args (closed set): `username` (canonical
 * grammar, lower-cased, non-reusable), `password` (secret, 12..1024 bytes), and
 * `role` (strict enum `admin`\|`read-only`, no default). The `password` value
 * never reaches a log, trace, error, audit row, or result (T-188); the handler
 * scrubs its plaintext copy after hashing. Result is a user-summary. The audit
 * `target_id` is the freshly-assigned opaque id (T-203).
 * @param service The user-management service; borrowed, must outlive the
 * registry.
 * @return The `user.create` descriptor.
 */
commands::CommandDescriptor makeUserCreateDescriptor(
    UserManagementService& service);

/**
 * @brief Builds the `user.disable` command descriptor (Task 07.0, T-186/T-187).
 *
 * `manage_users`, `sync`, mutating. Arg (closed set): `username`. Refuses
 * disabling the last active Admin (`invalid_request`, value-free); revokes the
 * target's sessions on success. Result is the post-change user-summary.
 * @param service The user-management service; borrowed, must outlive the
 * registry.
 * @return The `user.disable` descriptor.
 */
commands::CommandDescriptor makeUserDisableDescriptor(
    UserManagementService& service);

/**
 * @brief Builds the `user.enable` command descriptor (Task 07.0, T-187).
 *
 * `manage_users`, `sync`, mutating. Arg (closed set): `username`. Reactivates a
 * disabled account; never resurrects sessions. Result is the post-change
 * user-summary.
 * @param service The user-management service; borrowed, must outlive the
 * registry.
 * @return The `user.enable` descriptor.
 */
commands::CommandDescriptor makeUserEnableDescriptor(
    UserManagementService& service);

/**
 * @brief Builds the `user.reset_password` command descriptor (Task 07.0,
 * T-187/T-188/T-189).
 *
 * `manage_users`, `sync`, mutating. Args (closed set): `username`, `password`
 * (secret, 12..1024 bytes). ALWAYS revokes the target's sessions (a self-reset
 * therefore bounces the actor to login). The plaintext never reaches any sink
 * and is scrubbed after hashing. Result is the post-change user-summary (no
 * hash).
 * @param service The user-management service; borrowed, must outlive the
 * registry.
 * @return The `user.reset_password` descriptor.
 */
commands::CommandDescriptor makeUserResetPasswordDescriptor(
    UserManagementService& service);

/**
 * @brief Builds the `user.set_role` command descriptor (Task 07.0,
 * T-186/T-196).
 *
 * `manage_users`, `sync`, mutating. Args (closed set): `username`, `role`
 * (strict enum `admin`\|`read-only`). Refuses demoting the last active Admin
 * (`invalid_request`, value-free); revokes the target's sessions on success.
 * Result is the post-change user-summary.
 * @param service The user-management service; borrowed, must outlive the
 * registry.
 * @return The `user.set_role` descriptor.
 */
commands::CommandDescriptor makeUserSetRoleDescriptor(
    UserManagementService& service);

}  // namespace admin
}  // namespace url_shortener
