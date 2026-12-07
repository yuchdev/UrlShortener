#pragma once

#include <string>

struct ServerConfig;

namespace url_shortener::cli
{

/**
 * @brief Options for the `admin-create-first-admin` one-shot subcommand
 * (ADR 0004 §4, threat model R17/T-145).
 *
 * The password is **never** carried here: it is read from stdin at dispatch
 * time so it can never appear in `argv`/`ps`/shell history.
 */
struct AdminCreateFirstAdminOptions
{
    ///< The admin username to create (from `--username`); shape is the broker's
    ///< concern, not validated here beyond non-empty.
    std::string username;
};

/**
 * @brief Runs the `admin-create-first-admin` one-shot: creates the first admin
 * from a stdin password over `FirstAdminBootstrap` (ADR 0004 §4).
 *
 * A local-only bootstrap, never reachable over HTTP; dispatched in `main.cpp`
 * **before** any `io_context`/listener is constructed, so it binds no socket
 * (contract C5). Login is impossible until this has seeded the first admin.
 *
 * Behaviour (threat model R17/T-145):
 *  - resolves the **same** admin auth store as the server, from
 *    `config.admin.data_dir` via `admin::AdminAuthStore` (fails fast with a
 *    clear message when no admin data dir is configured);
 *  - reads the password from **stdin only** (never argv/env), with echo
 *    disabled when stdin is a TTY, stripping exactly one trailing newline;
 *  - refuses an empty/whitespace-only password and enforces a minimum length;
 *  - refuses (non-zero exit, generic message) when an active admin already
 *    exists;
 *  - never logs or prints the password or the resulting hash;
 *  - writes a `admin.create_first_admin` row into `admin_audit_log`.
 *
 * @param options The parsed options (username).
 * @param config The server configuration; `config.admin.data_dir` selects the
 * store.
 * @return Process exit code: `0` on success; `2` on a usage/input error (empty
 * username, bad/empty/short password, unreadable stdin); `3` when an active
 * admin already exists; `4` when the admin store is unconfigured or cannot be
 * opened.
 */
int RunAdminCreateFirstAdmin(const AdminCreateFirstAdminOptions& options,
                             const ServerConfig& config);

}  // namespace url_shortener::cli
