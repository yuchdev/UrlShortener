#define BOOST_TEST_MODULE admin_fingerprints_ips_api_test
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
#include "url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: integration (admin router over the auth stack + command registry +
//   the in-memory fingerprint/ip repos + the unified audit trail).
// Scenario: the fingerprint and ip read routes end-to-end. An Admin session
//   lists/gets; a read-only session is 403 not_authorized on every route
//   (T-167) and both outcomes write a bounded values-free identity read-audit
//   row (T-174). A hostile {id} is 400 before any command; an unknown relation
//   is 404. No response carries a *_hash or a full IP (T-168/T-169).
// On failure first check: AdminCommandEndpoints fingerprint/ip routes +
//   recordIdentityRead, the fingerprint.*/ip.* descriptors,
//   registerAdminCommands.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const std::string k_fid = "0123456789abcdef0123456789abcdef";
const std::string k_ipid = "fedcba9876543210fedcba9876543210";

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
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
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
        config.analytics_client_hash_salt = "test-identity-salt";

        storage::FingerprintRecord f;
        f.id = k_fid;
        f.provider = "thumbmark";
        f.confidence = 0.9;
        f.last_seen_at = 2000;
        f.fingerprint_hash = std::string(64, 'a');  // server-side only
        fingerprints.setFingerprints({f});

        storage::IpRecord ip;
        ip.id = k_ipid;
        ip.ip_coarse = "203.0.113.0/24";  // RFC 5737
        ip.last_seen_at = 2000;
        ip.ip_hash = std::string(64, 'c');  // server-side only
        ips.setIps({ip});

        sink = std::make_shared<admin::PersistentAuditSink>(
            audit_trail, observability::Logger("test_audit"));

        composition::CommandRuntimeOptions opts;
        admin::AdminRuntimeServices services;
        services.broker = &broker;
        services.audit = &audit_trail;
        services.fingerprints = &fingerprints;
        services.ip_addresses = &ips;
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

BOOST_AUTO_TEST_CASE(admin_lists_fingerprints_and_ips_no_hash)
{
    Harness h;
    const std::string token = h.login("admin", "secret");

    const auto fps = h.get("/admin/api/v1/fingerprints", token);
    BOOST_REQUIRE_EQUAL(fps.result_int(), 200);
    BOOST_TEST(fps.body().find(k_fid) != std::string::npos);
    BOOST_TEST(fps.body().find("_hash") == std::string::npos);
    BOOST_TEST(h.auditRows("fingerprint.list", "ok") >= 1u);

    const auto ips = h.get("/admin/api/v1/ips", token);
    BOOST_REQUIRE_EQUAL(ips.result_int(), 200);
    BOOST_TEST(ips.body().find("203.0.113.0/24") != std::string::npos);
    BOOST_TEST(ips.body().find("_hash") == std::string::npos);
    BOOST_TEST(h.auditRows("ip.list", "ok") >= 1u);
}

BOOST_AUTO_TEST_CASE(read_only_is_forbidden_and_audited)
{
    Harness h;
    const std::string token = h.login("viewer", "secret2");

    const auto fps = h.get("/admin/api/v1/fingerprints", token);
    BOOST_REQUIRE_EQUAL(fps.result_int(), 403);
    BOOST_TEST(fps.body().find("not_authorized") != std::string::npos);
    BOOST_TEST(h.auditRows("fingerprint.list", "not_authorized") >= 1u);

    const auto ips = h.get("/admin/api/v1/ips", token);
    BOOST_REQUIRE_EQUAL(ips.result_int(), 403);
    BOOST_TEST(h.auditRows("ip.list", "not_authorized") >= 1u);
}

BOOST_AUTO_TEST_CASE(admin_gets_single_fingerprint_and_ip)
{
    Harness h;
    const std::string token = h.login("admin", "secret");

    const auto fp = h.get("/admin/api/v1/fingerprints/" + k_fid, token);
    BOOST_REQUIRE_EQUAL(fp.result_int(), 200);
    BOOST_TEST(fp.body().find("\"risk_reasons\":[]") != std::string::npos);
    BOOST_TEST(fp.body().find("_hash") == std::string::npos);

    const auto ip = h.get("/admin/api/v1/ips/" + k_ipid, token);
    BOOST_REQUIRE_EQUAL(ip.result_int(), 200);
    BOOST_TEST(ip.body().find("203.0.113.0/24") != std::string::npos);
    BOOST_TEST(ip.body().find("_hash") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(hostile_id_is_400_before_any_command)
{
    Harness h;
    const std::string token = h.login("admin", "secret");
    // A 64-hex hash is not a valid 32-hex surrogate id.
    BOOST_TEST(
        h.get("/admin/api/v1/fingerprints/" + std::string(64, 'a'), token)
            .result_int()
        == 400);
    BOOST_TEST(h.get("/admin/api/v1/ips/aa%2fbb", token).result_int() == 400);
    BOOST_TEST(h.get("/admin/api/v1/ips/..", token).result_int() == 400);
}

// D1 regression: the `provider` filter on GET /fingerprints reaches the command
// and performs exact-match filtering end-to-end (before the fix it was silently
// dropped - adminFilterValue had no `provider` member - so every provider value
// returned the whole list). Two fingerprints with distinct providers are
// seeded; the filter must return only the matching one.
BOOST_AUTO_TEST_CASE(provider_filter_returns_only_matching_fingerprint)
{
    Harness h;
    const std::string token = h.login("admin", "secret");

    const std::string other_fid = "11111111111111111111111111111111";
    storage::FingerprintRecord f1;
    f1.id = k_fid;  // thumbmark
    f1.provider = "thumbmark";
    f1.last_seen_at = 2000;
    storage::FingerprintRecord f2;
    f2.id = other_fid;
    f2.provider = "noop";
    f2.last_seen_at = 2001;
    h.fingerprints.setFingerprints({f1, f2});

    const auto noop = h.get("/admin/api/v1/fingerprints?provider=noop", token);
    BOOST_REQUIRE_EQUAL(noop.result_int(), 200);
    BOOST_TEST(noop.body().find(other_fid) != std::string::npos);
    BOOST_TEST(noop.body().find(k_fid) == std::string::npos);

    const auto tm =
        h.get("/admin/api/v1/fingerprints?provider=thumbmark", token);
    BOOST_REQUIRE_EQUAL(tm.result_int(), 200);
    BOOST_TEST(tm.body().find(k_fid) != std::string::npos);
    BOOST_TEST(tm.body().find(other_fid) == std::string::npos);
}

// D1: the transport validates the provider value like the other filters -
// empty, over-long (> 64), and space-bearing values are 400 before any command.
BOOST_AUTO_TEST_CASE(provider_filter_rejects_malformed_values)
{
    Harness h;
    const std::string token = h.login("admin", "secret");

    BOOST_TEST(h.get("/admin/api/v1/fingerprints?provider=", token).result_int()
               == 400);
    BOOST_TEST(
        h.get("/admin/api/v1/fingerprints?provider=" + std::string(65, 'a'),
              token)
            .result_int()
        == 400);
    BOOST_TEST(
        h.get("/admin/api/v1/fingerprints?provider=a%20b", token).result_int()
        == 400);
}

BOOST_AUTO_TEST_CASE(related_and_unknown_relation)
{
    Harness h;
    const std::string token = h.login("admin", "secret");
    BOOST_TEST(h.get("/admin/api/v1/fingerprints/" + k_fid + "/ips", token)
                   .result_int()
               == 200);
    BOOST_TEST(
        h.get("/admin/api/v1/fingerprints/" + k_fid + "/regenerations", token)
            .result_int()
        == 200);
    BOOST_TEST(
        h.get("/admin/api/v1/ips/" + k_ipid + "/visitors", token).result_int()
        == 200);
    // An unknown relation matches no declared route -> 404 (router terminal).
    BOOST_TEST(h.get("/admin/api/v1/fingerprints/" + k_fid + "/bogus", token)
                   .result_int()
               == 404);
    BOOST_TEST(
        h.get("/admin/api/v1/ips/" + k_ipid + "/bogus", token).result_int()
        == 404);
}
