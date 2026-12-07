#include "url_shortener/security/auth_broker_service.hpp"

#include "url_shortener/security/auth_audit_log.hpp"

namespace
{
// A fixed, valid-format PBKDF2-SHA256 decoy hash (100k iterations) used to
// equalise login timing on the unknown/inactive-user path (threat model
// 0002-01.0 T-137/R9). Verifying any password against it always fails but
// performs the SAME PBKDF2 work as a real credential check, so the
// response-time delta that would otherwise enumerate valid usernames is
// removed. Not a secret: it protects no account and matches no real password.
const char* const kDecoyPasswordHash =
    "pbkdf2sha256:100000:0123456789abcdef0123456789abcdef:"
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
}  // namespace

AuthBrokerService::AuthBrokerService(UserCredentialsRepository& users,
                                     AuthSessionRepository& sessions,
                                     PasswordHasher& passwordHasher,
                                     TokenGenerator& tokenGenerator,
                                     AuthAuditLogRepository& auditLog,
                                     std::chrono::seconds sessionLifetime)
    : users_(users)
    , sessions_(sessions)
    , passwordHasher_(passwordHasher)
    , tokenGenerator_(tokenGenerator)
    , auditLog_(auditLog)
    , sessionLifetime_(sessionLifetime)
{
}

VerifyResult AuthBrokerService::verifyPassword(const std::string& username,
                                               const std::string& plainPassword)
{
    auto userOpt = users_.findByUsername(username);

    // Use a generic failure regardless of whether username or password is wrong
    // to avoid leaking which field failed.
    if (!userOpt || !userOpt->isActive) {
        // Dummy PBKDF2 against a fixed decoy hash so the unknown/inactive-user
        // branch does the same hashing work as a real verification, closing the
        // username-enumeration timing oracle (threat model T-137/R9). The
        // result is discarded; the outcome is always a generic failure.
        (void)passwordHasher_.verifyPassword(plainPassword, kDecoyPasswordHash);
        auditLog_.append(
            AuditAction::PasswordVerify, AuditResult::Failure, &username);
        return VerifyResult {false, std::nullopt};
    }

    const bool ok =
        passwordHasher_.verifyPassword(plainPassword, userOpt->passwordHash);
    if (!ok) {
        auditLog_.append(
            AuditAction::PasswordVerify, AuditResult::Failure, &username);
        return VerifyResult {false, std::nullopt};
    }

    users_.touchLastLogin(userOpt->id);
    auditLog_.append(AuditAction::PasswordVerify,
                     AuditResult::Success,
                     &username,
                     &userOpt->id);
    return VerifyResult {true, userOpt};
}

CreateSessionResult AuthBrokerService::createSession(
    const std::string& username,
    const std::string& plainPassword,
    const std::string* clientId)
{
    auto verifyRes = verifyPassword(username, plainPassword);
    if (!verifyRes.ok) {
        auditLog_.append(AuditAction::SessionCreate,
                         AuditResult::Failure,
                         &username,
                         nullptr,
                         clientId);
        return CreateSessionResult {false, {}, std::nullopt, std::nullopt};
    }

    const std::string rawToken = tokenGenerator_.generateToken(32);
    const std::string tokenHash = tokenGenerator_.hashToken(rawToken);
    const auto expiresAt = std::chrono::system_clock::now() + sessionLifetime_;

    AuthSession session = sessions_.createSession(
        verifyRes.user->id, tokenHash, expiresAt, clientId);

    auditLog_.append(AuditAction::SessionCreate,
                     AuditResult::Success,
                     &username,
                     &verifyRes.user->id,
                     clientId);

    CreateSessionResult result;
    result.ok = true;
    result.rawToken = rawToken;
    result.session = session;
    result.user = verifyRes.user;
    return result;
}

IntrospectResult AuthBrokerService::introspectToken(const std::string& rawToken)
{
    const std::string tokenHash = tokenGenerator_.hashToken(rawToken);
    auto sessionOpt = sessions_.findByTokenHash(tokenHash);

    if (!sessionOpt) {
        auditLog_.append(AuditAction::TokenIntrospect, AuditResult::Failure);
        return IntrospectResult {false, std::nullopt, std::nullopt};
    }

    const auto now = std::chrono::system_clock::now();
    if (!sessionOpt->isActive(now)) {
        auditLog_.append(AuditAction::TokenIntrospect, AuditResult::Failure);
        return IntrospectResult {false, std::nullopt, std::nullopt};
    }

    auto userOpt = users_.findById(sessionOpt->userId);
    // Reject when the owning user no longer exists OR is inactive. `findById`
    // already filters `is_active = 1`, so a disabled user yields nullopt; the
    // explicit `!isActive` check makes the invariant local and defensive so a
    // live admin session dies the moment its user is disabled (threat model
    // 0002-01.0 T-131, first half; session revocation on disable is Task 07.0).
    if (!userOpt || !userOpt->isActive) {
        auditLog_.append(AuditAction::TokenIntrospect, AuditResult::Failure);
        return IntrospectResult {false, std::nullopt, std::nullopt};
    }

    auditLog_.append(AuditAction::TokenIntrospect,
                     AuditResult::Success,
                     &userOpt->username,
                     &userOpt->id);

    IntrospectResult result;
    result.active = true;
    result.user = userOpt;
    result.session = sessionOpt;
    return result;
}

IntrospectResult AuthBrokerService::introspectTokenNoBump(
    const std::string& rawToken)
{
    const std::string tokenHash = tokenGenerator_.hashToken(rawToken);
    // Pure read: the returned session carries its STORED last_used_at so the
    // admin middleware can enforce idle against the pre-bump value (T-130).
    auto sessionOpt = sessions_.findByTokenHashNoBump(tokenHash);

    if (!sessionOpt) {
        auditLog_.append(AuditAction::TokenIntrospect, AuditResult::Failure);
        return IntrospectResult {false, std::nullopt, std::nullopt};
    }

    const auto now = std::chrono::system_clock::now();
    if (!sessionOpt->isActive(now)) {
        auditLog_.append(AuditAction::TokenIntrospect, AuditResult::Failure);
        return IntrospectResult {false, std::nullopt, std::nullopt};
    }

    auto userOpt = users_.findById(sessionOpt->userId);
    if (!userOpt || !userOpt->isActive) {
        auditLog_.append(AuditAction::TokenIntrospect, AuditResult::Failure);
        return IntrospectResult {false, std::nullopt, std::nullopt};
    }

    auditLog_.append(AuditAction::TokenIntrospect,
                     AuditResult::Success,
                     &userOpt->username,
                     &userOpt->id);

    IntrospectResult result;
    result.active = true;
    result.user = userOpt;
    result.session = sessionOpt;
    return result;
}

void AuthBrokerService::touchSession(const std::string& rawToken)
{
    const std::string tokenHash = tokenGenerator_.hashToken(rawToken);
    auto sessionOpt = sessions_.findByTokenHashNoBump(tokenHash);
    if (sessionOpt) {
        sessions_.touchLastUsed(sessionOpt->id);
    }
}

void AuthBrokerService::revokeToken(const std::string& rawToken)
{
    const std::string tokenHash = tokenGenerator_.hashToken(rawToken);
    sessions_.revokeByTokenHash(tokenHash);
    auditLog_.append(AuditAction::TokenRevoke, AuditResult::Success);
}

// static
AccessGuard AuthBrokerService::guardFor(const UserCredentials& user)
{
    return AccessGuard(user.controlSet);
}
