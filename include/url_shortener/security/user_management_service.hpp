#pragma once

#include <stdexcept>
#include <string>
#include <vector>

#include "url_shortener/security/access_guard.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"

namespace soci
{
class session;
}

/**
 * @brief The category of an expected @ref UserManagementService failure
 * (Task 07.0).
 *
 * Expected failures (a missing user, a username conflict, the last-admin
 * lockout guard, a weak password) are reported by throwing a
 * @ref UserManagementError carrying one of these, which the `user.*` command
 * handlers map onto a value-free `CommandError`. An authorization failure is
 * reported separately as `AccessDeniedError` (the registry already gates
 * `manage_users` before the handler runs, so it is not expected at runtime).
 */
enum class UserManagementErrorKind
{
    ///< The addressed user does not exist (`user.disable`/`enable`/
    ///< `set_role`/`reset_password` on an unknown username).
    not_found,

    ///< The username is already taken, including by a disabled (retained,
    ///< non-reusable) account (`user.create`).
    conflict,

    ///< The mutation would disable or demote the last active Admin (T-186).
    last_admin,

    ///< The supplied password violates the length policy (T-189). Carried for
    ///< completeness; the handler enforces the policy before calling the
    ///< service, so this is a guard rail.
    weak_password
};

/**
 * @brief An expected, value-free user-management failure (Task 07.0, T-186/
 * T-189/T-191).
 *
 * Its message names only a fixed reason (never a username value or a password),
 * so it is safe to log; the handler maps @ref kind onto a `CommandError` code.
 */
class UserManagementError : public std::runtime_error
{
public:
    /**
     * @brief Constructs the error with a category and a value-free message.
     * @param kind The failure category the handler maps onto a `CommandError`.
     * @param message Fixed, value-free reason text.
     */
    UserManagementError(UserManagementErrorKind kind,
                        const std::string& message)
        : std::runtime_error(message)
        , kind_(kind)
    {
    }

    /**
     * @brief The failure category.
     * @return The @ref UserManagementErrorKind this error carries.
     */
    UserManagementErrorKind kind() const noexcept { return kind_; }

private:
    ///< The failure category the handler maps onto a `CommandError`.
    UserManagementErrorKind kind_;
};

/**
 * @brief Admin-only user lifecycle operations (Task 01.0 + Task 07.0).
 *
 * Every method calls `guard.requireUserManagement()` and throws
 * `AccessDeniedError` if the guard's control set is not `Admin`. Usernames are
 * treated as the canonical lower-cased identity: the service lower-cases every
 * supplied username before compare/insert, so `Admin` and `admin` collide
 * through the `UNIQUE(username)` constraint and a disabled username can never
 * be reused.
 *
 * Only the three mutations whose correctness depends on a read-decide-write
 * invariant run inside ONE `BEGIN IMMEDIATE` transaction on @ref db_:
 * `createUser` (the username-uniqueness check + insert must be atomic),
 * `deactivateUser` and `setUserRole` (the last-active-Admin lockout guard,
 * T-186, must read the other-active-admin count and write in the same
 * transaction). This is why two concurrent Admins demoting or disabling each
 * other cannot both pass the "there is still another admin" check — exactly one
 * succeeds and the other is refused with @ref
 * UserManagementErrorKind::last_admin. `enableUser` and `resetPassword` are
 * deliberately NOT wrapped: each is a single self-contained `UPDATE` with no
 * cross-row invariant (re-enabling cannot lock admins out; a password reset has
 * no last-admin concern), so a bare statement is already atomic and concurrent
 * calls are a benign last-write-wins.
 *
 * `deactivateUser`/`setUserRole`/`resetPassword` revoke the target's sessions
 * through @ref sessions_ (required for `resetPassword`, defence in depth for
 * the other two; `setUserRole` only on an actual role change); `enableUser`
 * never resurrects sessions. A self-action needs no special branch: revoking
 * the target's sessions revokes the actor's current session too when the target
 * is the actor, so the actor is bounced to login on the next request (T-195).
 *
 * Lifetime: does not own any collaborator; the caller must keep @ref users_,
 * @ref passwordHasher_, @ref auditLog_, @ref sessions_, and the SOCI session
 * @ref db_ alive for at least as long as this object exists. All five are
 * constructed over the SAME admin auth store session.
 */
class UserManagementService
{
public:
    /**
     * @brief Stores references to collaborators; starts no background work.
     * @param users User credential store; must outlive this object.
     * @param passwordHasher Used to hash plaintext passwords before storage;
     * must outlive this object.
     * @param auditLog Destination for user lifecycle audit entries (the broker
     * log); must outlive this object.
     * @param sessions Session store used to revoke a user's live sessions on
     * disable/reset/role-change (T-187); must outlive this object.
     * @param db The SOCI session backing @p users / @p sessions, used for the
     * one `BEGIN IMMEDIATE` count-and-mutate transaction (T-186); must outlive
     * this object and be the same session the repositories wrap.
     */
    UserManagementService(UserCredentialsRepository& users,
                          PasswordHasher& passwordHasher,
                          AuthAuditLogRepository& auditLog,
                          AuthSessionRepository& sessions,
                          soci::session& db);

    /**
     * @brief Creates a new user account with the given role.
     *
     * Lower-cases @p username, then (inside one `BEGIN IMMEDIATE` transaction)
     * refuses a username already taken by any account — active or disabled —
     * with @ref UserManagementErrorKind::conflict, hashes @p plainPassword, and
     * inserts the row. Appends an `AuditAction::UserCreate` /
     * `AuditResult::Success` broker-log entry.
     * @param guard Must permit user management (i.e. hold `Admin`).
     * @param username The login name for the new user; lower-cased and must be
     * unique (including against disabled rows).
     * @param plainPassword The plaintext password; hashed before storage, never
     * logged or returned.
     * @param controlSet Role to assign to the new account.
     * @return The newly created `UserCredentials` record.
     * @throws AccessDeniedError if @p guard does not permit user management.
     * @throws UserManagementError (`conflict`) if the username is already
     * taken.
     */
    UserCredentials createUser(const AccessGuard& guard,
                               const std::string& username,
                               const std::string& plainPassword,
                               ControlSet controlSet);

    /**
     * @brief Returns all users known to the credential store.
     * @param guard Must permit user management (i.e. hold `Admin`).
     * @return All `UserCredentials` records (active and inactive), ordered by
     * `created_at` ascending.
     * @throws AccessDeniedError if @p guard does not permit user management.
     */
    std::vector<UserCredentials> listUsers(const AccessGuard& guard);

    /**
     * @brief Deactivates the account identified by @p username.
     *
     * Runs the last-active-Admin guard and the `is_active = 0` write inside one
     * `BEGIN IMMEDIATE` transaction (T-186): disabling the last active Admin is
     * refused with @ref UserManagementErrorKind::last_admin. On success revokes
     * all of the target's sessions (T-187) and appends an
     * `AuditAction::UserDeactivate` / `AuditResult::Success` broker-log entry.
     * @param guard Must permit user management (i.e. hold `Admin`).
     * @param username The login name of the user to deactivate; lower-cased.
     * @return The post-change `UserCredentials` record (`isActive == false`).
     * @throws AccessDeniedError if @p guard does not permit user management.
     * @throws UserManagementError (`not_found`) if no such user exists;
     * (`last_admin`) if the target is the last active Admin.
     */
    UserCredentials deactivateUser(const AccessGuard& guard,
                                   const std::string& username);

    /**
     * @brief Reactivates a previously deactivated account.
     *
     * Sets `is_active = 1`. Does NOT resurrect sessions — a re-enabled user
     * logs in fresh (@see resetPassword / @see deactivateUser which revoke).
     * Appends an `AuditAction::UserEnable` / `AuditResult::Success` broker-log
     * entry.
     * @param guard Must permit user management (i.e. hold `Admin`).
     * @param username The login name of the user to re-enable; lower-cased.
     * @return The post-change `UserCredentials` record (for the user summary).
     * @throws AccessDeniedError if @p guard does not permit user management.
     * @throws UserManagementError (`not_found`) if no such user exists.
     */
    UserCredentials enableUser(const AccessGuard& guard,
                               const std::string& username);

    /**
     * @brief Changes the account's role.
     *
     * Refuses (@ref UserManagementErrorKind::last_admin) when the change would
     * demote the LAST active Admin; the count-and-mutate runs in one
     * `BEGIN IMMEDIATE` transaction (no TOCTOU). On a role that actually
     * changes it revokes the target's sessions (defence in depth; per-request
     * introspection also drops the privilege on the next request); a **no-op**
     * same-role change does NOT revoke sessions (privilege did not change, so a
     * same-role action on yourself must not sign you out). Always appends an
     * `AuditAction::UserRoleChange` / `AuditResult::Success` broker-log entry.
     * @param guard Must permit user management (i.e. hold `Admin`).
     * @param username The login name of the user to re-role; lower-cased.
     * @param controlSet The role to assign.
     * @return The post-change `UserCredentials` record.
     * @throws AccessDeniedError if @p guard does not permit user management.
     * @throws UserManagementError (`not_found`) if no such user exists;
     * (`last_admin`) if the change would leave no active Admin.
     */
    UserCredentials setUserRole(const AccessGuard& guard,
                                const std::string& username,
                                ControlSet controlSet);

    /**
     * @brief Re-hashes and stores a new password.
     *
     * The plaintext is never logged or returned and is zeroised after hashing.
     * ALWAYS revokes ALL of the target's sessions (required, not defence in
     * depth — a reset must evict a stolen or concurrent session). For a
     * self-reset the actor's own session is among those revoked, so the actor
     * is bounced to login (T-195). Appends an `AuditAction::UserPasswordReset`
     * / `AuditResult::Success` broker-log entry.
     * @param guard Must permit user management (i.e. hold `Admin`).
     * @param username The login name of the user whose password is reset;
     * lower-cased.
     * @param plainPassword The new plaintext password; hashed, then zeroised.
     * @return The post-change `UserCredentials` record.
     * @throws AccessDeniedError if @p guard does not permit user management.
     * @throws UserManagementError (`not_found`) if no such user exists.
     */
    UserCredentials resetPassword(const AccessGuard& guard,
                                  const std::string& username,
                                  const std::string& plainPassword);

private:
    /**
     * @brief Reads a user row by username regardless of its `is_active` flag.
     *
     * Unlike `UserCredentialsRepository::findByUsername` (which filters
     * `is_active = 1`), this returns a disabled row too, so the service can
     * reactivate, re-role, reset, and detect reuse of a disabled username.
     * @param username The lower-cased login name.
     * @return The row (active or inactive), or `std::nullopt` when none exists.
     */
    std::optional<UserCredentials> findAnyByUsername(
        const std::string& username);

    /**
     * @brief Counts active Admin accounts other than @p excludeId.
     * @param excludeId The user id to exclude from the count (the mutation
     * target), or empty to count all active Admins.
     * @return The number of active Admin accounts whose id differs from
     * @p excludeId. `long long` to match the SQL `COUNT(*)` width (PostgreSQL
     * `bigint`), never a 32-bit `int`.
     */
    long long countOtherActiveAdmins(const std::string& excludeId);

    ///< User credential store; not owned, must outlive this object.
    UserCredentialsRepository& users_;

    ///< Password hasher; not owned, must outlive this object.
    PasswordHasher& passwordHasher_;

    ///< Broker audit log sink; not owned, must outlive this object.
    AuthAuditLogRepository& auditLog_;

    ///< Session store for revocation on disable/reset/role-change (T-187); not
    ///< owned, must outlive this object.
    AuthSessionRepository& sessions_;

    ///< SOCI session for the `BEGIN IMMEDIATE` count-and-mutate transactions
    ///< (T-186); not owned, must outlive this object, same session the
    ///< repositories wrap.
    soci::session& db_;
};
