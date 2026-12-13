#define BOOST_TEST_MODULE admin_url_pairs_detail_update_test
#include <chrono>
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
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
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
#include "url_shortener/storage/i_admin_audit_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: integration (admin url-pair detail GET + PATCH mutation over the
// full router -> registry -> link service -> store, ADR 0004 §3/§5/§7/§8,
// T-162/T-163/T-164/T-166).
// Scenario: GET /url-pairs/{slug} returns link.get; PATCH {enabled:false}
// disables for an Admin and is refused not_authorized (no side effect) for a
// read-only session; a missing CSRF token is 403; an unknown field and
// target_url are 400 invalid_request with no mutation; the registry writes one
// admin_audit_log row per attempt (success, not_authorized, not_found,
// validation) with NO argument values; a failing audit repository still lets
// the mutation succeed while incrementing failure_count; last-write-wins
// preserves unrelated fields. Boundaries: Admin vs read-only; CSRF
// present/absent; {} no-op; unknown slug; sentinel tag/campaign never in an
// audit row. On failure first check: AdminCommandEndpoints::runMutationRoute,
// command_registry emit_audit, PersistentAuditSink::appendRow.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using url_shortener::storage::AdminAuditPage;
using url_shortener::storage::AdminAuditQuery;
using url_shortener::storage::inmemory::InMemoryAdminAuditRepository;

namespace
{

const std::string k_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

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

/// An audit repository whose append always fails (T-163): used to prove a lost
/// audit write never fails the already-committed mutation.
class FailingAuditRepository : public storage::IAdminAuditRepository
{
public:
    bool append(const storage::AdminAuditRecord&, std::string* error) override
    {
        if (error != nullptr) {
            *error = "backend unavailable";
        }
        return false;
    }
    bool query(const storage::AdminAuditQuery&,
               storage::AdminAuditPage*,
               std::string* error) override
    {
        if (error != nullptr) {
            *error = "backend unavailable";
        }
        return false;
    }
    bool deleteOlderThan(std::int64_t,
                         std::size_t,
                         std::size_t*,
                         std::string* error) override
    {
        if (error != nullptr) {
            *error = "backend unavailable";
        }
        return false;
    }
};

std::string extractField(const std::string& body, const std::string& key)
{
    const std::string probe = "\"" + key + "\":\"";
    const auto pos = body.find(probe);
    if (pos == std::string::npos) {
        return {};
    }
    const auto start = pos + probe.size();
    const auto end = body.find('"', start);
    return body.substr(start, end - start);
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
        std::make_shared<admin::AdminAuthService>(broker, limiter, 1000, 60);
    InMemoryAdminAuditRepository audit_repo;
    std::shared_ptr<admin::PersistentAuditSink> sink;
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminRouter> router;

    explicit Harness(storage::IAdminAuditRepository* audit_override = nullptr)
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        users.createUser(
            "viewer", hasher.hashPassword("viewpw"), ControlSet::User);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";

        // The admin runtime installs the PersistentAuditSink as the registry's
        // commands::IAuditSink (ADR 0004 §8), so every mutating command's audit
        // row lands in admin_audit_log — exactly as production wires it.
        sink = std::make_shared<admin::PersistentAuditSink>(
            audit_override != nullptr ? *audit_override : audit_repo,
            observability::Logger("test-admin-audit"));

        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        opts.audit_sink = sink;
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc,
            composition::shareRegistry(runtime),
            config.admin,
            sink,
            "test-salt"));
    }

    void createLink(const std::string& slug, const std::string& url)
    {
        commands::CallerContext caller;
        caller.principal = "test";
        caller.control_set = ControlSet::Admin;
        caller.transport = "test";
        commands::args_builder args;
        args.add_string("target_url", url);
        args.add_string("slug", slug);
        commands::CommandRequest req;
        req.v = 1;
        req.id = "setup";
        req.command = "link.create";
        req.args_json = args.str();
        BOOST_REQUIRE(runtime->registry->execute(caller, req).ok);
    }

    bhttp::response<bhttp::string_body> dispatch(
        bhttp::request<bhttp::string_body>& req)
    {
        return router->dispatch(req, config, false, std::nullopt);
    }

    static bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                                  const std::string& target)
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }

    struct Session
    {
        std::string cookie;
        std::string csrf;
    };

    Session login(const std::string& user, const std::string& pw)
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() =
            "{\"username\":\"" + user + "\",\"password\":\"" + pw + "\"}";
        r.prepare_payload();
        const auto res = dispatch(r);
        BOOST_REQUIRE_EQUAL(res.result_int(), 200);
        const auto header = res[bhttp::field::set_cookie];
        const std::string s(header.data(), header.size());
        const std::string key = "admin_session=";
        const auto pos = s.find(key);
        const auto start = pos + key.size();
        const auto end = s.find(';', start);
        Session out;
        out.cookie = s.substr(start, end - start);
        out.csrf = extractField(res.body(), "csrf_token");
        return out;
    }

    bhttp::response<bhttp::string_body> getDetail(const Session& ses,
                                                  const std::string& slug)
    {
        auto r = req(bhttp::verb::get, "/admin/api/v1/url-pairs/" + slug);
        r.set(bhttp::field::cookie, "admin_session=" + ses.cookie);
        return dispatch(r);
    }

    // PATCH with CSRF (default) or without (with_csrf=false).
    bhttp::response<bhttp::string_body> patch(const Session& ses,
                                              const std::string& slug,
                                              const std::string& body,
                                              bool with_csrf = true)
    {
        auto r = req(bhttp::verb::patch, "/admin/api/v1/url-pairs/" + slug);
        r.set(bhttp::field::cookie, "admin_session=" + ses.cookie);
        r.set(bhttp::field::content_type, "application/json");
        if (with_csrf) {
            r.set("X-CSRF-Token", ses.csrf);
        }
        r.body() = body;
        r.prepare_payload();
        return dispatch(r);
    }

    AdminAuditPage allRows()
    {
        AdminAuditQuery q;
        AdminAuditPage page;
        std::string err;
        BOOST_REQUIRE(audit_repo.query(q, &page, &err));
        return page;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(get_detail_returns_link_get_result)
{
    Harness h;
    h.createLink("det-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");
    const auto res = h.getDetail(ses, "det-1");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"slug\":\"det-1\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(get_detail_unknown_slug_is_404_not_found)
{
    Harness h;
    const auto ses = h.login("admin", "secret");
    const auto res = h.getDetail(ses, "missing");
    BOOST_REQUIRE_EQUAL(res.result_int(), 404);
    BOOST_TEST(res.body().find("\"code\":\"not_found\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(patch_disable_then_enable_round_trips)
{
    Harness h;
    h.createLink("mut-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    // The link view reflects enabled state via the derived `status` field.
    const auto off = h.patch(ses, "mut-1", "{\"enabled\":false}");
    BOOST_REQUIRE_EQUAL(off.result_int(), 200);
    BOOST_TEST(off.body().find("\"status\":\"disabled\"") != std::string::npos);

    const auto on =
        h.patch(ses, "mut-1", "{\"enabled\":true,\"tags\":[\"a\"]}");
    BOOST_REQUIRE_EQUAL(on.result_int(), 200);
    BOOST_TEST(on.body().find("\"status\":\"active\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(patch_without_csrf_is_403)
{
    Harness h;
    h.createLink("csrf-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");
    const auto res = h.patch(ses, "csrf-1", "{\"enabled\":false}", false);
    BOOST_REQUIRE_EQUAL(res.result_int(), 403);
    BOOST_TEST(res.body().find("\"code\":\"csrf_failed\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(readonly_session_patch_is_not_authorized_no_side_effect)
{
    Harness h;
    h.createLink("ro-1", "https://example.com/1");
    const auto ses = h.login("viewer", "viewpw");
    const auto res = h.patch(ses, "ro-1", "{\"enabled\":false}");
    BOOST_REQUIRE_EQUAL(res.result_int(), 403);
    BOOST_TEST(res.body().find("\"code\":\"not_authorized\"")
               != std::string::npos);
    // No side effect: the link is still active when read by an admin.
    const auto admin = h.login("admin", "secret");
    const auto detail = h.getDetail(admin, "ro-1");
    BOOST_TEST(detail.body().find("\"status\":\"active\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(unknown_field_and_target_url_are_400_no_mutation)
{
    Harness h;
    h.createLink("imm-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    const auto bogus = h.patch(ses, "imm-1", "{\"bogus\":1}");
    BOOST_REQUIRE_EQUAL(bogus.result_int(), 400);
    BOOST_TEST(bogus.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);

    const auto target =
        h.patch(ses, "imm-1", "{\"target_url\":\"https://evil.example\"}");
    BOOST_REQUIRE_EQUAL(target.result_int(), 400);
    BOOST_TEST(target.body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
    // The target never changed.
    const auto detail = h.getDetail(ses, "imm-1");
    BOOST_TEST(detail.body().find("https://example.com/1")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(empty_body_is_a_noop_200)
{
    Harness h;
    h.createLink("noop-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");
    const auto res = h.patch(ses, "noop-1", "{}");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"slug\":\"noop-1\"") != std::string::npos);
}

// T-166: last-write-wins; a tags update does not clear a previously-set
// campaign.
BOOST_AUTO_TEST_CASE(partial_update_preserves_unrelated_fields)
{
    Harness h;
    h.createLink("lww-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    const auto c = h.patch(ses, "lww-1", "{\"campaign\":{\"name\":\"camp1\"}}");
    BOOST_REQUIRE_EQUAL(c.result_int(), 200);
    const auto t = h.patch(ses, "lww-1", "{\"tags\":[\"keep\"]}");
    BOOST_REQUIRE_EQUAL(t.result_int(), 200);

    const auto detail = h.getDetail(ses, "lww-1");
    BOOST_TEST(detail.body().find("camp1")
               != std::string::npos);  // not cleared
    BOOST_TEST(detail.body().find("keep") != std::string::npos);
}

// T-163: one audit row per mutating attempt (success, not_authorized,
// not_found, validation) with NO argument values.
BOOST_AUTO_TEST_CASE(audit_one_row_per_attempt_without_values)
{
    Harness h;
    h.createLink("aud-1", "https://example.com/1");
    const auto admin = h.login("admin", "secret");
    const auto viewer = h.login("viewer", "viewpw");

    // success (with a sentinel tag + campaign value that must NOT be audited)
    BOOST_REQUIRE_EQUAL(h.patch(admin,
                                "aud-1",
                                "{\"tags\":[\"SENTINELTAG\"],"
                                "\"campaign\":{\"name\":\"SENTINELCAMP\"}}")
                            .result_int(),
                        200);
    // not_authorized (read-only)
    BOOST_REQUIRE_EQUAL(
        h.patch(viewer, "aud-1", "{\"enabled\":false}").result_int(), 403);
    // not_found (unknown slug, still a valid-grammar slug)
    BOOST_REQUIRE_EQUAL(
        h.patch(admin, "nope-xyz", "{\"enabled\":false}").result_int(), 404);
    // validation failure (unknown field) still audits one row
    BOOST_REQUIRE_EQUAL(h.patch(admin, "aud-1", "{\"bogus\":1}").result_int(),
                        400);

    const auto page = h.allRows();
    // Four link.update attempts -> four rows (plus possibly login rows, which
    // this trail is not wired for here).
    std::size_t link_update_rows = 0;
    // Field NAMES (never values) distinguish the attempts (finding 1 / ruling
    // a): the tag+campaign edit, the enabled toggle, and the bogus-field
    // attempt each carry their own sorted name set in metadata_json.
    bool saw_tags_campaign = false;
    bool saw_enabled = false;
    bool saw_bogus = false;
    for (const auto& row : page.items) {
        if (row.action == "link.update") {
            ++link_update_rows;
        }
        // No argument values anywhere in the row.
        const std::string meta = row.metadata_json.value_or("");
        BOOST_TEST(row.target_id.find("SENTINEL") == std::string::npos);
        BOOST_TEST(meta.find("SENTINEL") == std::string::npos);
        BOOST_TEST(row.result.find("SENTINEL") == std::string::npos);
        if (meta == "{\"fields\":[\"campaign\",\"tags\"]}") {
            saw_tags_campaign = true;
        }
        if (meta == "{\"fields\":[\"enabled\"]}") {
            saw_enabled = true;
        }
        if (meta == "{\"fields\":[\"bogus\"]}") {
            saw_bogus = true;
        }
    }
    BOOST_TEST(link_update_rows == 4U);
    BOOST_TEST(saw_tags_campaign);
    BOOST_TEST(saw_enabled);
    BOOST_TEST(saw_bogus);
}

// T-163: a failing audit repository never fails the committed mutation.
BOOST_AUTO_TEST_CASE(failing_audit_repo_does_not_fail_mutation)
{
    FailingAuditRepository failing;
    Harness h(&failing);
    h.createLink("fail-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");
    const auto res = h.patch(ses, "fail-1", "{\"enabled\":false}");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(res.body().find("\"status\":\"disabled\"") != std::string::npos);
    BOOST_TEST(h.sink->failure_count() >= 1U);
}

// A wrong method on the detail path is 405 with an Allow header; an unknown
// admin API path is the terminal 404.
BOOST_AUTO_TEST_CASE(wrong_method_405_and_unknown_path_404)
{
    Harness h;
    h.createLink("m-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    auto del =
        Harness::req(bhttp::verb::delete_, "/admin/api/v1/url-pairs/m-1");
    del.set(bhttp::field::cookie, "admin_session=" + ses.cookie);
    del.set(bhttp::field::content_type, "application/json");
    del.set("X-CSRF-Token", ses.csrf);
    const auto res405 = h.dispatch(del);
    BOOST_REQUIRE_EQUAL(res405.result_int(), 405);
    const auto allow = res405[bhttp::field::allow];
    const std::string allow_s(allow.data(), allow.size());
    BOOST_TEST(allow_s.find("GET") != std::string::npos);
    BOOST_TEST(allow_s.find("PATCH") != std::string::npos);

    auto unknown = Harness::req(bhttp::verb::get, "/admin/api/v1/not-a-route");
    unknown.set(bhttp::field::cookie, "admin_session=" + ses.cookie);
    BOOST_REQUIRE_EQUAL(h.dispatch(unknown).result_int(), 404);
}
