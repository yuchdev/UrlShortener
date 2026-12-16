#pragma once

#include <cstdint>
#include <memory>

#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"

class AuthAuditLogRepository;
class AuthBrokerService;
class AuthSessionRepository;
class IRateLimiter;
class UserCredentialsRepository;
class UserManagementService;

namespace url_shortener
{

class AdminHttpServer;

namespace app
{
class LinkBackendHandle;
}  // namespace app

namespace commands
{
class CommandRegistry;
}  // namespace commands

namespace composition
{
struct CommandRuntime;
}  // namespace composition

namespace storage::sql
{
class SqlAdminAnalyticsRepository;
class SqlAdminAuditRepository;
class SqlFingerprintRepository;
class SqlIpAddressRepository;
class SqlVisitorProfileRepository;
}  // namespace storage::sql

namespace admin
{

class AdminAuthService;
class AdminAuthStore;
class PersistentAuditSink;

/**
 * @brief Optional overrides for @ref AdminStack::create.
 */
struct AdminStackOptions
{
    ///< The one clock of the admin stack (login throttle, session idle/absolute
    ///< expiry, list/mutation/identity throttles, `analytics.overview` default
    ///< range). Null (the default) selects an owned `SystemClock`. Tests inject
    ///< a shared `ManualClock` to drive every window deterministically.
    std::shared_ptr<const IClock> clock;
};

/**
 * @brief The single owner of the whole admin-console listener stack (ADR 0004
 * §1; ARCHITECTURE.md "Admin listener ownership").
 *
 * Owns, in **dependency order** (a dependency is always declared before its
 * dependants, so destruction runs listener-first, store-last): the unified
 * audit repository and sink -> the credential/session/audit-log repositories
 * -> password hasher and token generator -> `AuthBrokerService` -> the clock
 * -> the login throttle -> the admin-analytics and identity repositories ->
 * `UserManagementService` -> the admin `CommandRuntime` -> `AdminAuthService`
 * -> `AdminHttpServer` (which owns the `AdminRouter`).
 *
 * Two complementary guarantees make the stack inherently lifetime-safe:
 * - **Structural ownership (this class).** It is non-copyable and non-movable
 *   and is only reachable through the `std::unique_ptr` returned by
 *   @ref create, so the declaration order above is the one and only teardown
 *   order; no caller can reorder, reset or leak a single member.
 * - **Shared ownership (the HTTP layer).** The router's middleware/endpoints
 *   co-own the `AdminAuthService`, the registry (aliased onto the whole
 *   `CommandRuntime` via `composition::shareRegistry`), the clock and the
 *   audit sink by `std::shared_ptr`, so the router can never dangle even if
 *   it outlived this object's own handles. Those shared handles never leave
 *   the stack (the router is owned by the server, which is owned here), so no
 *   external holder can stretch them past the raw-borrowed internals.
 *
 * Accessors return references valid for this object's lifetime; callers that
 * borrow them (e.g. the retention jobs in `main`) must be destroyed first.
 * The `ServerConfig` and `app::LinkBackendHandle` are borrowed for the stack's
 * lifetime (both are process-lifetime objects in `main`). The
 * `AdminAuthStore` is co-owned because `main` also uses it for the tracking
 * pipeline before the stack is built.
 */
class AdminStack
{
public:
    /**
     * @brief Builds the whole admin stack over an opened auth store; does not
     * bind or start the listener (see @ref run).
     * @param config Runtime configuration; borrowed, must outlive the stack.
     * @param backend The active link-backend handle the command runtime's
     * lister/service borrow; must outlive the stack.
     * @param store The opened, migrated admin auth store; co-owned, must be non-null.
     * @param options Optional overrides (clock).
     * @return The ready, not-yet-listening stack.
     * @throws std::invalid_argument when @p store is null.
     * @throws std::runtime_error (or a storage error) on an unrecoverable wiring failure.
     */
    static std::unique_ptr<AdminStack> create(const ServerConfig& config,
                                              const app::LinkBackendHandle& backend,
                                              std::shared_ptr<AdminAuthStore> store,
                                              AdminStackOptions options = {});

    AdminStack(const AdminStack&) = delete;
    AdminStack& operator=(const AdminStack&) = delete;
    AdminStack(AdminStack&&) = delete;
    AdminStack& operator=(AdminStack&&) = delete;

    /**
     * @brief Stops the listener (joining its thread) before any member it
     * reaches is destroyed, then tears down in reverse declaration order.
     */
    ~AdminStack();

    /**
     * @brief Binds the loopback acceptor and starts the dedicated admin thread.
     * @throws std::runtime_error when the acceptor cannot bind/listen.
     */
    void run();

    /**
     * @brief Stops the listener and joins its thread; idempotent.
     */
    void stop();

    /**
     * @brief The listener's bound port (diagnostics/tests).
     * @return The bound port after @ref run, else `0`.
     */
    [[nodiscard]] std::uint16_t boundPort() const;

    /**
     * @brief The one persistent audit sink (shared with the runtime and the
     * transport auth stack).
     * @return A reference valid for this object's lifetime.
     */
    PersistentAuditSink& auditSink();

    /**
     * @brief The unified `admin_audit_log` repository.
     * @return A reference valid for this object's lifetime.
     */
    storage::sql::SqlAdminAuditRepository& auditRepository();

    /**
     * @brief The transport-auth service (diagnostics/tests).
     * @return A reference valid for this object's lifetime.
     */
    AdminAuthService& authService();

    /**
     * @brief The admin command registry (diagnostics/tests).
     * @return A reference valid for this object's lifetime.
     */
    commands::CommandRegistry& registry();

private:
    ///< Only @ref create constructs a stack.
    AdminStack(const ServerConfig& config, std::shared_ptr<AdminAuthStore> store);

    ///< Runtime configuration; borrowed for the stack's lifetime.
    const ServerConfig& _config;

    ///< The admin auth store (SOCI session + path); co-owned with `main`.
    std::shared_ptr<AdminAuthStore> _store;

    ///< The unified `admin_audit_log` trail (own connection).
    std::shared_ptr<storage::sql::SqlAdminAuditRepository> _audit_repo;

    ///< The one persistent audit sink over @ref _audit_repo.
    std::shared_ptr<PersistentAuditSink> _audit_sink;

    ///< Credential/session/auth-audit repositories over the store session.
    std::unique_ptr<UserCredentialsRepository> _users;
    std::unique_ptr<AuthSessionRepository> _sessions;
    std::unique_ptr<AuthAuditLogRepository> _auth_audit;

    ///< Password hashing and token minting primitives the broker borrows.
    PasswordHasher _hasher;
    TokenGenerator _token_generator;

    ///< The credential/session broker.
    std::unique_ptr<AuthBrokerService> _broker;

    ///< The stack's one clock; declared before every throttle that borrows it.
    std::shared_ptr<const IClock> _clock;

    ///< Login throttle the auth service borrows.
    std::unique_ptr<IRateLimiter> _login_limiter;

    ///< Admin-analytics and identity read repositories (own connections).
    std::unique_ptr<storage::sql::SqlAdminAnalyticsRepository> _analytics_repo;
    std::unique_ptr<storage::sql::SqlVisitorProfileRepository> _visitor_repo;
    std::unique_ptr<storage::sql::SqlFingerprintRepository> _fingerprint_repo;
    std::unique_ptr<storage::sql::SqlIpAddressRepository> _ip_repo;

    ///< Console-user lifecycle service backing `user.*`.
    std::unique_ptr<UserManagementService> _user_mgmt;

    ///< The admin command runtime (registry + handler dependencies).
    std::shared_ptr<composition::CommandRuntime> _runtime;

    ///< The transport-auth service; shared with the router.
    std::shared_ptr<AdminAuthService> _auth_service;

    ///< The admin listener (owns the router). Declared last: destroyed first.
    std::unique_ptr<AdminHttpServer> _server;
};

}  // namespace admin
}  // namespace url_shortener
