#define BOOST_TEST_MODULE SecurityAuthBrokerServiceTest
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"

static void createSchema(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS app_users ("
          "id TEXT PRIMARY KEY, username TEXT NOT NULL UNIQUE, password_hash "
          "TEXT NOT NULL,"
          "control_set TEXT NOT NULL, is_active INTEGER NOT NULL DEFAULT 1,"
          "created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, "
          "last_login_at INTEGER NULL"
          ")";
    db << "CREATE TABLE IF NOT EXISTS auth_sessions ("
          "id TEXT PRIMARY KEY, user_id TEXT NOT NULL, client_id TEXT NULL,"
          "token_hash TEXT NOT NULL UNIQUE,"
          "created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL,"
          "revoked_at INTEGER NULL, last_used_at INTEGER NULL"
          ")";
    db << "CREATE TABLE IF NOT EXISTS auth_audit_log ("
          "id TEXT PRIMARY KEY, client_id TEXT NULL, username TEXT NULL, "
          "user_id TEXT NULL,"
          "action TEXT NOT NULL, result TEXT NOT NULL, reason TEXT NULL, "
          "created_at INTEGER NOT NULL"
          ")";
}

// Counts verifyPassword invocations (and still hashes) so a test can assert the
// dummy-PBKDF2 path runs on the unknown/inactive branch (R9).
struct CountingHasher : PasswordHasher
{
    mutable int verify_calls = 0;
    bool verifyPassword(const std::string& password,
                        const std::string& passwordHash) const override
    {
        ++verify_calls;
        return PasswordHasher::verifyPassword(password, passwordHash);
    }
};

struct Fixture
{
    soci::session db;
    UserCredentialsRepository users;
    AuthSessionRepository sessions;
    PasswordHasher hasher;
    TokenGenerator tokenGen;
    AuthAuditLogRepository audit;
    AuthBrokerService broker;

    Fixture()
        : db(soci::sqlite3, ":memory:")
        , users(db)
        , sessions(db)
        , audit(db)
        , broker(
              users, sessions, hasher, tokenGen, audit, std::chrono::hours(1))
    {
        createSchema(db);
        const auto hash = hasher.hashPassword("secret");
        users.createUser("testuser", hash, ControlSet::User);
    }
};

BOOST_FIXTURE_TEST_CASE(correct_credentials_verify, Fixture)
{
    auto result = broker.verifyPassword("testuser", "secret");
    BOOST_TEST(result.ok);
    BOOST_TEST(result.user.has_value());
    BOOST_TEST(result.user->username == "testuser");
}

BOOST_FIXTURE_TEST_CASE(wrong_password_does_not_verify, Fixture)
{
    auto result = broker.verifyPassword("testuser", "wrong");
    BOOST_TEST(!result.ok);
}

BOOST_FIXTURE_TEST_CASE(unknown_user_does_not_verify, Fixture)
{
    auto result = broker.verifyPassword("nobody", "secret");
    BOOST_TEST(!result.ok);
}

BOOST_FIXTURE_TEST_CASE(session_created_with_correct_credentials, Fixture)
{
    auto result = broker.createSession("testuser", "secret");
    BOOST_TEST(result.ok);
    BOOST_TEST(!result.rawToken.empty());
    BOOST_TEST(result.session.has_value());
}

BOOST_FIXTURE_TEST_CASE(token_introspects_as_active, Fixture)
{
    auto created = broker.createSession("testuser", "secret");
    BOOST_REQUIRE(created.ok);

    auto introspect = broker.introspectToken(created.rawToken);
    BOOST_TEST(introspect.active);
}

BOOST_FIXTURE_TEST_CASE(revoked_token_introspects_as_inactive, Fixture)
{
    auto created = broker.createSession("testuser", "secret");
    BOOST_REQUIRE(created.ok);

    broker.revokeToken(created.rawToken);
    auto introspect = broker.introspectToken(created.rawToken);
    BOOST_TEST(!introspect.active);
}

BOOST_FIXTURE_TEST_CASE(raw_token_is_not_stored_in_sessions, Fixture)
{
    auto created = broker.createSession("testuser", "secret");
    BOOST_REQUIRE(created.ok);

    // The stored token_hash must not equal the raw token
    BOOST_TEST(created.session->tokenHash != created.rawToken);
}

// R2 (threat model 0002-01.0 T-131, first half): disabling the owning user
// must make a live session fail introspection immediately.
BOOST_FIXTURE_TEST_CASE(introspect_rejects_disabled_user, Fixture)
{
    auto created = broker.createSession("testuser", "secret");
    BOOST_REQUIRE(created.ok);
    BOOST_TEST(broker.introspectToken(created.rawToken).active);

    users.deactivateUser("testuser");
    BOOST_TEST(!broker.introspectToken(created.rawToken).active);
    BOOST_TEST(!broker.introspectTokenNoBump(created.rawToken).active);
}

// R1 (threat model T-130): the no-bump introspection must expose the stored
// pre-bump last_used_at so an idle check is meaningful. A fresh session has no
// last_used_at yet; introspectToken (which bumps) then sets it to "now".
BOOST_FIXTURE_TEST_CASE(nobump_introspection_does_not_set_last_used, Fixture)
{
    auto created = broker.createSession("testuser", "secret");
    BOOST_REQUIRE(created.ok);

    auto pre = broker.introspectTokenNoBump(created.rawToken);
    BOOST_REQUIRE(pre.active);
    BOOST_REQUIRE(pre.session.has_value());
    // No activity recorded yet: last_used_at is still absent after a no-bump
    // read.
    BOOST_TEST(!pre.session->lastUsedAt.has_value());

    // The bumping introspection records activity...
    auto bumped = broker.introspectToken(created.rawToken);
    BOOST_REQUIRE(bumped.active);
    BOOST_TEST(bumped.session->lastUsedAt.has_value());

    // ...which a subsequent no-bump read then observes (pre-bump value
    // visible).
    auto after = broker.introspectTokenNoBump(created.rawToken);
    BOOST_REQUIRE(after.active);
    BOOST_TEST(after.session->lastUsedAt.has_value());
}

// R9 (T-137): verifyPassword must run PBKDF2 on the unknown-user and
// inactive-user branches too (dummy hash) so the timing does not leak whether a
// username exists. Assert the hasher's verify is invoked on both branches.
BOOST_AUTO_TEST_CASE(dummy_pbkdf2_runs_for_unknown_and_inactive_user)
{
    soci::session db(soci::sqlite3, ":memory:");
    UserCredentialsRepository users(db);
    AuthSessionRepository sessions(db);
    CountingHasher hasher;
    TokenGenerator tokenGen;
    AuthAuditLogRepository audit(db);
    AuthBrokerService broker(
        users, sessions, hasher, tokenGen, audit, std::chrono::hours(1));
    createSchema(db);
    users.createUser("active", hasher.hashPassword("pw"), ControlSet::User);
    users.createUser("gone", hasher.hashPassword("pw"), ControlSet::User);
    users.deactivateUser("gone");

    const int before = hasher.verify_calls;
    // Unknown user: must still hash (dummy).
    BOOST_TEST(!broker.verifyPassword("nobody", "pw").ok);
    BOOST_TEST(hasher.verify_calls == before + 1);

    // Inactive user: must still hash (dummy).
    BOOST_TEST(!broker.verifyPassword("gone", "pw").ok);
    BOOST_TEST(hasher.verify_calls == before + 2);

    // Known active user with a wrong password: one real verify.
    BOOST_TEST(!broker.verifyPassword("active", "wrong").ok);
    BOOST_TEST(hasher.verify_calls == before + 3);
}
