#define BOOST_TEST_MODULE admin_visitor_profiles_api_test
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: integration (admin router over the auth stack + command registry +
//   the in-memory visitor-profile repo + the unified audit trail).
// Scenario: the three visitor routes end-to-end. An Admin session lists/gets;
//   a read-only session is 403 not_authorized on every visitor route (T-167),
//   and BOTH outcomes write a bounded values-free identity read-audit row
//   (T-174). A hostile {id} (a/b, %2f, 64-hex hash, ..) is 400 before any
//   command; an unknown relation is 404; a wrong method is 405 + Allow. No
//   response carries a *_hash (T-168).
// On failure first check: AdminCommandEndpoints identity routes +
// recordIdentityRead,
//   the visitor.* descriptors, registerAdminCommands' visitor wiring.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const std::string k_vid = "0123456789abcdef0123456789abcdef";

void createSchema(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS app_users ("
          "id TEXT PRIMARY KEY, username TEXT NOT NULL UNIQUE, "
          "password_hash TEXT NOT NULL, control_set TEXT NOT NULL, "
          "is_active INTEGER NOT NULL DEFAULT 1, created_at INTEGER NOT NULL, "
          "updated_at INTEGER NOT NULL, last_login_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_sessions ("
          "id TEXT PRIMARY KEY, user_id TEXT NOT NULL, client_id TEXT NULL, "
          "token_hash TEXT NOT NULL UNIQUE, created_at INTEGER NOT NULL, "
          "expires_at INTEGER NOT NULL, revoked_at INTEGER NULL, "
          "last_used_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_audit_log ("
          "id TEXT PRIMARY KEY, client_id TEXT NULL, username TEXT NULL, "
          "user_id TEXT NULL, action TEXT NOT NULL, result TEXT NOT NULL, "
          "reason TEXT NULL, created_at INTEGER NOT NULL)";
}

struct Harness
{
    soci::session db {soci::sqlite3, ":memory:"};
    UserCredentialsRepository users {db};
    AuthSessionRepository sessions {db};
    PasswordHasher hasher;
    TokenGenerator tokenGen;
    AuthAuditLogRepository audit {db};
    AuthBrokerService broker {
        users, sessions, hasher, tokenGen, audit, std::chrono::hours(8)};
    SystemClock clock;
    InMemoryRateLimiter limiter {clock};
    ServerConfig config;
    app::LinkBackendHandle backend;
    std::shared_ptr<admin::AdminAuthService> svc =
        std::make_shared<admin::AdminAuthService>(broker, limiter, 100, 60);
    storage::InMemoryVisitorProfileRepository visitors;
    storage::inmemory::InMemoryAdminAuditRepository audit_trail;
    std::shared_ptr<admin::PersistentAuditSink> sink;
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        users.createUser(
            "viewer", hasher.hashPassword("secret2"), ControlSet::User);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        // A non-empty identity salt so the read-audit rows carry a hashed peer
        // (T-174). Synthetic test salt; never a real secret.
        config.analytics_client_hash_salt = "test-identity-salt";

        storage::VisitorProfileRecord v;
        v.id = k_vid;
        v.last_seen_at = 2000;
        v.first_seen_at = 1000;
        visitors.setProfiles({v});

        sink = std::make_shared<admin::PersistentAuditSink>(
            audit_trail, observability::Logger("test_audit"));

        composition::CommandRuntimeOptions opts;
        admin::AdminRuntimeServices services;
        services.broker = &broker;
        services.audit = &audit_trail;
        services.visitor_profiles = &visitors;
        opts.admin = services;
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc,
            composition::shareRegistry(runtime),
            config.admin,
            sink,
            config.analytics_client_hash_salt));
    }

    static bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                                  const std::string& target)
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }

    bhttp::response<bhttp::string_body> dispatch(
        bhttp::request<bhttp::string_body>& r)
    {
        return router->dispatch(r, config, false, std::nullopt);
    }

    bhttp::response<bhttp::string_body> dispatchFrom(
        bhttp::request<bhttp::string_body>& r,
        const boost::asio::ip::address& peer)
    {
        return router->dispatch(r, config, false, peer);
    }

    bhttp::response<bhttp::string_body> getFrom(
        const std::string& target,
        const std::string& token,
        const boost::asio::ip::address& peer)
    {
        auto r = req(bhttp::verb::get, target);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatchFrom(r, peer);
    }

    // The `source_ip_hash` of the newest audit row for (action, result), or an
    // empty optional when the row has none / no such row exists.
    std::optional<std::string> auditSourceIpHash(const std::string& action,
                                                 const std::string& result)
    {
        storage::AdminAuditQuery q;
        storage::AdminAuditPage page;
        std::string error;
        audit_trail.query(q, &page, &error);
        for (const storage::AdminAuditRecord& row : page.items) {
            if (row.action == action && row.result == result) {
                return row.source_ip_hash;
            }
        }
        return std::nullopt;
    }

    std::string login(const std::string& user, const std::string& pass)
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() =
            "{\"username\":\"" + user + "\",\"password\":\"" + pass + "\"}";
        r.prepare_payload();
        const auto res = dispatch(r);
        const auto header = res[bhttp::field::set_cookie];
        const std::string s(header.data(), header.size());
        const std::string key = "admin_session=";
        const auto pos = s.find(key);
        const auto start = pos + key.size();
        const auto end = s.find(';', start);
        return s.substr(start, end - start);
    }

    bhttp::response<bhttp::string_body> get(const std::string& target,
                                            const std::string& token)
    {
        auto r = req(bhttp::verb::get, target);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatch(r);
    }

    std::size_t auditRows(const std::string& action, const std::string& result)
    {
        storage::AdminAuditQuery q;
        storage::AdminAuditPage page;
        std::string error;
        audit_trail.query(q, &page, &error);
        std::size_t n = 0;
        for (const storage::AdminAuditRecord& row : page.items) {
            if (row.action == action && row.result == result) {
                ++n;
            }
        }
        return n;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(admin_lists_visitors_and_read_audit_row_written)
{
    Harness h;
    const std::string token = h.login("admin", "secret");
    const auto res = h.get("/admin/api/v1/visitor-profiles", token);
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find(k_vid) != std::string::npos);
    BOOST_TEST(res.body().find("_hash") == std::string::npos);
    // One values-free identity read-audit row (success).
    BOOST_TEST(h.auditRows("visitor.list", "ok") >= 1u);
}

BOOST_AUTO_TEST_CASE(read_only_is_forbidden_and_audited)
{
    Harness h;
    const std::string token = h.login("viewer", "secret2");
    const auto res = h.get("/admin/api/v1/visitor-profiles", token);
    BOOST_REQUIRE_EQUAL(res.result_int(), 403);
    BOOST_TEST(res.body().find("not_authorized") != std::string::npos);
    // The denial is audited values-free (T-174).
    BOOST_TEST(h.auditRows("visitor.list", "not_authorized") >= 1u);
}

BOOST_AUTO_TEST_CASE(admin_gets_single_visitor)
{
    Harness h;
    const std::string token = h.login("admin", "secret");
    const auto res = h.get("/admin/api/v1/visitor-profiles/" + k_vid, token);
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"related\":{") != std::string::npos);
    BOOST_TEST(res.body().find("_hash") == std::string::npos);
    BOOST_TEST(h.auditRows("visitor.get", "ok") >= 1u);
}

BOOST_AUTO_TEST_CASE(hostile_id_is_400_before_any_command)
{
    Harness h;
    const std::string token = h.login("admin", "secret");
    // A 64-hex hash is not a valid 32-hex surrogate id.
    BOOST_TEST(
        h.get("/admin/api/v1/visitor-profiles/" + std::string(64, 'a'), token)
            .result_int()
        == 400);
    // Encoded separator.
    BOOST_TEST(
        h.get("/admin/api/v1/visitor-profiles/aa%2fbb", token).result_int()
        == 400);
    // Dot-segment.
    BOOST_TEST(h.get("/admin/api/v1/visitor-profiles/..", token).result_int()
               == 400);
    // Wrong charset / length.
    BOOST_TEST(
        h.get("/admin/api/v1/visitor-profiles/not-an-id", token).result_int()
        == 400);
}

BOOST_AUTO_TEST_CASE(related_and_unknown_relation)
{
    Harness h;
    const std::string token = h.login("admin", "secret");
    BOOST_TEST(
        h.get("/admin/api/v1/visitor-profiles/" + k_vid + "/events", token)
            .result_int()
        == 200);
    BOOST_TEST(
        h.get("/admin/api/v1/visitor-profiles/" + k_vid + "/fingerprints",
              token)
            .result_int()
        == 200);
    // An unknown relation matches no declared route -> 404 (router terminal).
    BOOST_TEST(
        h.get("/admin/api/v1/visitor-profiles/" + k_vid + "/bogus", token)
            .result_int()
        == 404);
}

BOOST_AUTO_TEST_CASE(identity_read_audit_row_carries_hashed_peer)
{
    // T-174: every identity read-audit row carries the HASHED peer
    // (`source_ip_hash`), computed with the same ClientIdHasher mechanism as
    // the login/permission_denied rows — never the raw IP, never the salt.
    Harness h;
    const std::string token = h.login("admin", "secret");
    const auto peer = boost::asio::ip::make_address("203.0.113.9");  // RFC 5737
    const auto res = h.getFrom("/admin/api/v1/visitor-profiles", token, peer);
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);

    const std::optional<std::string> hash =
        h.auditSourceIpHash("visitor.list", "ok");
    BOOST_REQUIRE(hash.has_value());
    BOOST_TEST(!hash->empty());
    // The stored value is a hash, never the raw peer and never the salt.
    BOOST_TEST(*hash != "203.0.113.9");
    BOOST_TEST(hash->find("203.0.113.9") == std::string::npos);
    BOOST_TEST(hash->find("test-identity-salt") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(mutating_method_on_identity_route_is_rejected)
{
    // Identity routes are GET-only. A mutating method is rejected end-to-end:
    // the session middleware intercepts a Content-Type-less DELETE with 415
    // before route resolution (the dispatch-level 405 + Allow for a known GET
    // shape is covered by the adapter unit tests). Either way, never 200.
    Harness h;
    const std::string token = h.login("admin", "secret");
    auto r =
        Harness::req(bhttp::verb::delete_, "/admin/api/v1/visitor-profiles");
    r.set(bhttp::field::cookie, "admin_session=" + token);
    const auto res = h.dispatch(r);
    const int code = res.result_int();
    BOOST_TEST((code == 405 || code == 415));
    BOOST_TEST(code != 200);
}
