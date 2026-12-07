#include <chrono>
#include <string>

#include "url_shortener/security/user_management_service.hpp"

#include <openssl/crypto.h>
#include <soci/soci.h>

#include "url_shortener/security/auth_audit_log.hpp"

namespace
{

/**
 * @brief Lower-cases the ASCII letters of a username (the canonical stored
 * identity).
 * @param value The username as supplied.
 * @return @p value with every `A`-`Z` byte folded to lower case.
 */
std::string toLowerAscii(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (const char ch : value) {
        const unsigned char byte = static_cast<unsigned char>(ch);
        out.push_back(byte >= 'A' && byte <= 'Z'
                          ? static_cast<char>(byte - 'A' + 'a')
                          : ch);
    }
    return out;
}

/**
 * @brief Converts a SOCI epoch-seconds column to a wall-clock time point.
 * @param epoch Seconds since the Unix epoch.
 * @return The corresponding `system_clock::time_point`.
 */
std::chrono::system_clock::time_point fromEpoch(long long epoch)
{
    return std::chrono::system_clock::time_point(std::chrono::seconds(epoch));
}

/**
 * @brief Current wall-clock time as epoch seconds.
 * @return Seconds since the Unix epoch.
 */
long long nowEpoch()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

UserManagementService::UserManagementService(UserCredentialsRepository& users,
                                             PasswordHasher& passwordHasher,
                                             AuthAuditLogRepository& auditLog,
                                             AuthSessionRepository& sessions,
                                             soci::session& db)
    : users_(users)
    , passwordHasher_(passwordHasher)
    , auditLog_(auditLog)
    , sessions_(sessions)
    , db_(db)
{
}

std::optional<UserCredentials> UserManagementService::findAnyByUsername(
    const std::string& username)
{
    std::string id, pwHash, controlSetStr;
    int isActive = 0;
    long long createdAt = 0, updatedAt = 0, lastLoginRaw = 0;
    soci::indicator lastLoginInd = soci::i_null;

    soci::statement st =
        (db_.prepare
             << "SELECT id, password_hash, control_set, is_active, created_at, "
                "updated_at, last_login_at FROM app_users WHERE username = "
                ":username",
         soci::use(username),
         soci::into(id),
         soci::into(pwHash),
         soci::into(controlSetStr),
         soci::into(isActive),
         soci::into(createdAt),
         soci::into(updatedAt),
         soci::into(lastLoginRaw, lastLoginInd));
    st.execute();
    if (!st.fetch()) {
        return std::nullopt;
    }

    UserCredentials u;
    u.id = id;
    u.username = username;
    u.passwordHash = pwHash;
    u.controlSet = controlSetFromString(controlSetStr);
    u.isActive = (isActive != 0);
    u.createdAt = fromEpoch(createdAt);
    u.updatedAt = fromEpoch(updatedAt);
    if (lastLoginInd == soci::i_ok) {
        u.lastLoginAt = fromEpoch(lastLoginRaw);
    }
    return u;
}

long long UserManagementService::countOtherActiveAdmins(
    const std::string& excludeId)
{
    // `COUNT(1)` is a 64-bit count on PostgreSQL (bigint); read it into a
    // `long long`, never a 32-bit int.
    long long count = 0;
    db_ << "SELECT COUNT(1) FROM app_users WHERE control_set = 'admin' AND "
           "is_active = 1 AND id <> :id",
        soci::use(excludeId), soci::into(count);
    return count;
}

UserCredentials UserManagementService::createUser(
    const AccessGuard& guard,
    const std::string& username,
    const std::string& plainPassword,
    ControlSet controlSet)
{
    guard.requireUserManagement();
    const std::string lowered = toLowerAscii(username);
    const std::string passwordHash =
        passwordHasher_.hashPassword(plainPassword);

    UserCredentials user;
    // One transaction: the existence check and the insert are atomic, so two
    // concurrent creates of the same username cannot both pass the check
    // (the second blocks on the write lock, then sees the committed row).
    db_ << "BEGIN IMMEDIATE";
    try {
        if (findAnyByUsername(lowered).has_value()) {
            db_ << "ROLLBACK";
            throw UserManagementError(UserManagementErrorKind::conflict,
                                      "username already exists");
        }
        user = users_.createUser(lowered, passwordHash, controlSet);
        db_ << "COMMIT";
    } catch (const UserManagementError&) {
        throw;
    } catch (...) {
        db_ << "ROLLBACK";
        throw;
    }

    auditLog_.append(
        AuditAction::UserCreate, AuditResult::Success, &lowered, &user.id);
    return user;
}

std::vector<UserCredentials> UserManagementService::listUsers(
    const AccessGuard& guard)
{
    guard.requireUserManagement();
    return users_.listUsers();
}

UserCredentials UserManagementService::deactivateUser(
    const AccessGuard& guard, const std::string& username)
{
    guard.requireUserManagement();
    const std::string lowered = toLowerAscii(username);

    std::string targetId;
    db_ << "BEGIN IMMEDIATE";
    try {
        std::optional<UserCredentials> current = findAnyByUsername(lowered);
        if (!current.has_value()) {
            db_ << "ROLLBACK";
            throw UserManagementError(UserManagementErrorKind::not_found,
                                      "user not found");
        }
        // Last-active-Admin guard (T-186): refuse disabling the only remaining
        // active Admin, inside the same transaction as the write.
        if (current->isActive && current->controlSet == ControlSet::Admin
            && countOtherActiveAdmins(current->id) == 0)
        {
            db_ << "ROLLBACK";
            throw UserManagementError(UserManagementErrorKind::last_admin,
                                      "cannot disable the last active admin");
        }
        targetId = current->id;
        const long long now = nowEpoch();
        db_ << "UPDATE app_users SET is_active = 0, updated_at = :updated_at "
               "WHERE id = :id",
            soci::use(now), soci::use(targetId);
        db_ << "COMMIT";
    } catch (const UserManagementError&) {
        throw;
    } catch (...) {
        db_ << "ROLLBACK";
        throw;
    }

    // Defence in depth (T-187): drop the disabled user's live sessions now; the
    // per-request introspection re-read would drop them on the next call
    // anyway.
    sessions_.revokeAllForUser(targetId);
    auditLog_.append(
        AuditAction::UserDeactivate, AuditResult::Success, &lowered, &targetId);

    std::optional<UserCredentials> after = findAnyByUsername(lowered);
    return after.value();
}

UserCredentials UserManagementService::enableUser(const AccessGuard& guard,
                                                  const std::string& username)
{
    guard.requireUserManagement();
    const std::string lowered = toLowerAscii(username);

    std::optional<UserCredentials> current = findAnyByUsername(lowered);
    if (!current.has_value()) {
        throw UserManagementError(UserManagementErrorKind::not_found,
                                  "user not found");
    }
    const long long now = nowEpoch();
    db_ << "UPDATE app_users SET is_active = 1, updated_at = :updated_at WHERE "
           "id = :id",
        soci::use(now), soci::use(current->id);

    // Enable never resurrects sessions (T-187): a re-enabled user logs in
    // fresh.
    auditLog_.append(
        AuditAction::UserEnable, AuditResult::Success, &lowered, &current->id);

    std::optional<UserCredentials> after = findAnyByUsername(lowered);
    return after.value();
}

UserCredentials UserManagementService::setUserRole(const AccessGuard& guard,
                                                   const std::string& username,
                                                   ControlSet controlSet)
{
    guard.requireUserManagement();
    const std::string lowered = toLowerAscii(username);

    std::string targetId;
    // Whether the role actually changed. A no-op set_role (same role) must NOT
    // revoke the target's sessions - a privilege that did not change is not a
    // demotion, so a same-role PATCH on yourself should not sign you out
    // (T-187 only requires revocation as defence in depth for an actual
    // privilege change).
    bool roleChanged = false;
    db_ << "BEGIN IMMEDIATE";
    try {
        std::optional<UserCredentials> current = findAnyByUsername(lowered);
        if (!current.has_value()) {
            db_ << "ROLLBACK";
            throw UserManagementError(UserManagementErrorKind::not_found,
                                      "user not found");
        }
        // Last-active-Admin guard (T-186): refuse demoting the only remaining
        // active Admin to read-only, atomically with the write.
        if (controlSet == ControlSet::User && current->isActive
            && current->controlSet == ControlSet::Admin
            && countOtherActiveAdmins(current->id) == 0)
        {
            db_ << "ROLLBACK";
            throw UserManagementError(UserManagementErrorKind::last_admin,
                                      "cannot demote the last active admin");
        }
        roleChanged = current->controlSet != controlSet;
        targetId = current->id;
        const std::string controlSetStr = toString(controlSet);
        const long long now = nowEpoch();
        db_ << "UPDATE app_users SET control_set = :control_set, updated_at = "
               ":updated_at WHERE id = :id",
            soci::use(controlSetStr), soci::use(now), soci::use(targetId);
        db_ << "COMMIT";
    } catch (const UserManagementError&) {
        throw;
    } catch (...) {
        db_ << "ROLLBACK";
        throw;
    }

    // Defence in depth (T-187): drop the target's live sessions so a demotion
    // (or promotion) takes effect immediately, not only on the next
    // introspection - but only when the role actually changed.
    if (roleChanged) {
        sessions_.revokeAllForUser(targetId);
    }
    auditLog_.append(
        AuditAction::UserRoleChange, AuditResult::Success, &lowered, &targetId);

    std::optional<UserCredentials> after = findAnyByUsername(lowered);
    return after.value();
}

UserCredentials UserManagementService::resetPassword(
    const AccessGuard& guard,
    const std::string& username,
    const std::string& plainPassword)
{
    guard.requireUserManagement();
    const std::string lowered = toLowerAscii(username);

    std::optional<UserCredentials> current = findAnyByUsername(lowered);
    if (!current.has_value()) {
        throw UserManagementError(UserManagementErrorKind::not_found,
                                  "user not found");
    }

    std::string passwordHash = passwordHasher_.hashPassword(plainPassword);
    const long long now = nowEpoch();
    db_ << "UPDATE app_users SET password_hash = :password_hash, updated_at = "
           ":updated_at WHERE id = :id",
        soci::use(passwordHash), soci::use(now), soci::use(current->id);
    // The derived hash is not a plaintext, but zeroise the local copy anyway.
    if (!passwordHash.empty()) {
        OPENSSL_cleanse(&passwordHash[0], passwordHash.size());
    }

    // ALWAYS revoke (T-187): a reset must evict a stolen/concurrent session.
    // For a self-reset the actor's own session is among those revoked, so the
    // actor is bounced to login on the next request (T-195).
    sessions_.revokeAllForUser(current->id);
    auditLog_.append(AuditAction::UserPasswordReset,
                     AuditResult::Success,
                     &lowered,
                     &current->id);

    std::optional<UserCredentials> after = findAnyByUsername(lowered);
    return after.value();
}
