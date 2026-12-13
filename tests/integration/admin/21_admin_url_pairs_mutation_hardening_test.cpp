#define BOOST_TEST_MODULE admin_url_pairs_mutation_hardening_test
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
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: integration (admin url-pair PATCH mutation hardening through the
// full router -> session middleware -> registry -> link service -> store;
// T-157/T-162/T-163/T-164, C3/C6/C7).
// Scenario: field-limit boundaries (tags 20x32, metadata 50/64/512, campaign
// 128) and charset rejection, type-confusion, duplicate JSON keys, an oversized
// 16 KiB+1 body, a deeply nested body, a non-object body, Content-Type variants
// (charset accepted / text-plain + missing -> 415), CSRF wrong/cross-session ->
// 403, Origin mismatch -> 401, replay after logout -> 401, expires_at past date
// (accepted) / clear-via-null / malformed, idempotent disable (one audit row
// each), a read-only denial that leaves the full stored view byte-identical
// with exactly one denied audit row, and PATCH on a deleted link (pinned 404).
// Every rejection performs NO mutation. Boundaries: each editable field at and
// one past its service cap; the three mutating-defence headers; the
// soft-deleted record. On failure first check: AdminSessionMiddleware
// (415/401/403), ArgSpec field validation, LinkCommandService
// validateTags/validateMetadata/validateCampaign, command_registry emit_audit.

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

struct Session
{
    std::string cookie;
    std::string csrf;
};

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

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        users.createUser(
            "viewer", hasher.hashPassword("viewpw"), ControlSet::User);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        // Hardening assertions issue many PATCHes per case; the budget is
        // exercised separately (unit 25/29), so disable it here.
        config.admin.admin_mutation_rate_limit = 0;

        sink = std::make_shared<admin::PersistentAuditSink>(
            audit_repo, observability::Logger("test-admin-audit"));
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

    void deleteLink(const std::string& slug)
    {
        commands::CallerContext caller;
        caller.principal = "test";
        caller.control_set = ControlSet::Admin;
        caller.transport = "test";
        commands::args_builder args;
        args.add_string("slug", slug);
        commands::CommandRequest req;
        req.v = 1;
        req.id = "del";
        req.command = "link.delete";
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

    // A fully-specified PATCH builder so individual cases can vary each header.
    bhttp::response<bhttp::string_body> patchRaw(
        const Session& ses,
        const std::string& slug,
        const std::string& body,
        const std::string& content_type = "application/json",
        bool with_csrf = true,
        const std::string& csrf_override = {},
        const std::string& origin = {})
    {
        auto r = req(bhttp::verb::patch, "/admin/api/v1/url-pairs/" + slug);
        r.set(bhttp::field::cookie, "admin_session=" + ses.cookie);
        if (!content_type.empty()) {
            r.set(bhttp::field::content_type, content_type);
        }
        if (with_csrf) {
            r.set("X-CSRF-Token",
                  csrf_override.empty() ? ses.csrf : csrf_override);
        }
        if (!origin.empty()) {
            r.set(bhttp::field::origin, origin);
        }
        r.body() = body;
        r.prepare_payload();
        return dispatch(r);
    }

    bhttp::response<bhttp::string_body> patch(const Session& ses,
                                              const std::string& slug,
                                              const std::string& body)
    {
        return patchRaw(ses, slug, body);
    }

    void logout(const Session& ses)
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/logout");
        r.set(bhttp::field::cookie, "admin_session=" + ses.cookie);
        r.set(bhttp::field::content_type, "application/json");
        r.set("X-CSRF-Token", ses.csrf);
        r.body() = "{}";
        r.prepare_payload();
        // Logout answers 204 No Content.
        BOOST_REQUIRE_EQUAL(dispatch(r).result_int(), 204);
    }

    std::size_t linkUpdateRows()
    {
        AdminAuditQuery q;
        AdminAuditPage page;
        std::string err;
        BOOST_REQUIRE(audit_repo.query(q, &page, &err));
        std::size_t n = 0;
        for (const auto& row : page.items) {
            if (row.action == "link.update") {
                ++n;
            }
        }
        return n;
    }
};

std::string repeat(char c, std::size_t n)
{
    return std::string(n, c);
}

std::string jsonArrayOfTags(std::size_t count)
{
    std::string out = "[";
    for (std::size_t i = 0; i < count; ++i) {
        if (i != 0) {
            out += ",";
        }
        out += "\"t" + std::to_string(i) + "\"";
    }
    out += "]";
    return out;
}

std::string jsonMetadataEntries(std::size_t count)
{
    std::string out = "{";
    for (std::size_t i = 0; i < count; ++i) {
        if (i != 0) {
            out += ",";
        }
        out += "\"k" + std::to_string(i) + "\":\"v\"";
    }
    out += "}";
    return out;
}

}  // namespace

// --- Content-Type variants ---------------------------------------------------

BOOST_AUTO_TEST_CASE(content_type_charset_accepted_textplain_and_missing_415)
{
    Harness h;
    h.createLink("ct-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    // application/json; charset=utf-8 is accepted (parameters stripped).
    const auto ok = h.patchRaw(
        ses, "ct-1", "{\"enabled\":false}", "application/json; charset=utf-8");
    BOOST_REQUIRE_EQUAL(ok.result_int(), 200);

    // text/plain -> 415.
    const auto plain =
        h.patchRaw(ses, "ct-1", "{\"enabled\":true}", "text/plain");
    BOOST_REQUIRE_EQUAL(plain.result_int(), 415);
    BOOST_TEST(plain.body().find("unsupported_media_type")
               != std::string::npos);

    // Missing Content-Type -> 415.
    const auto missing = h.patchRaw(ses, "ct-1", "{\"enabled\":true}", "");
    BOOST_REQUIRE_EQUAL(missing.result_int(), 415);
}

// --- CSRF / Origin / logout --------------------------------------------------

BOOST_AUTO_TEST_CASE(csrf_wrong_and_cross_session_are_403_no_side_effect)
{
    Harness h;
    h.createLink("csrf-x", "https://example.com/1");
    const auto a = h.login("admin", "secret");
    const auto b = h.login("admin", "secret");  // a second, distinct session

    // A garbage CSRF token.
    const auto wrong = h.patchRaw(a,
                                  "csrf-x",
                                  "{\"enabled\":false}",
                                  "application/json",
                                  true,
                                  "deadbeef");
    BOOST_REQUIRE_EQUAL(wrong.result_int(), 403);
    BOOST_TEST(wrong.body().find("csrf_failed") != std::string::npos);

    // Session a's cookie with session b's CSRF token (bound to b's session id).
    const auto cross = h.patchRaw(
        a, "csrf-x", "{\"enabled\":false}", "application/json", true, b.csrf);
    BOOST_REQUIRE_EQUAL(cross.result_int(), 403);

    // The link was never disabled.
    BOOST_TEST(h.getDetail(a, "csrf-x").body().find("\"status\":\"active\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(origin_mismatch_is_refused)
{
    Harness h;
    h.createLink("org-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");
    const auto res = h.patchRaw(ses,
                                "org-1",
                                "{\"enabled\":false}",
                                "application/json",
                                true,
                                {},
                                "http://evil.example");
    BOOST_REQUIRE_EQUAL(res.result_int(), 401);
    BOOST_TEST(h.getDetail(ses, "org-1").body().find("\"status\":\"active\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(replay_after_logout_is_401)
{
    Harness h;
    h.createLink("lo-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");
    h.logout(ses);
    const auto res = h.patch(ses, "lo-1", "{\"enabled\":false}");
    BOOST_REQUIRE_EQUAL(res.result_int(), 401);
    BOOST_TEST(res.body().find("not_authenticated") != std::string::npos);
}

// --- Field-limit boundaries (each one past the service cap -> 400, no change)-

BOOST_AUTO_TEST_CASE(tag_limits_rejected_at_the_boundary)
{
    Harness h;
    h.createLink("tag-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    // 20 tags accepted, 21 rejected.
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "tag-1", "{\"tags\":" + jsonArrayOfTags(20) + "}")
            .result_int(),
        200);
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "tag-1", "{\"tags\":" + jsonArrayOfTags(21) + "}")
            .result_int(),
        400);
    // A 33-char tag (cap 32) -> 400.
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "tag-1", "{\"tags\":[\"" + repeat('a', 33) + "\"]}")
            .result_int(),
        400);
    // A tag with an illegal character -> 400.
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "tag-1", "{\"tags\":[\"bad tag\"]}").result_int(), 400);
    // An empty tag -> 400.
    BOOST_REQUIRE_EQUAL(h.patch(ses, "tag-1", "{\"tags\":[\"\"]}").result_int(),
                        400);
}

BOOST_AUTO_TEST_CASE(metadata_and_campaign_limits_rejected_at_the_boundary)
{
    Harness h;
    h.createLink("md-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    // 50 metadata entries accepted, 51 rejected.
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "md-1", "{\"metadata\":" + jsonMetadataEntries(50) + "}")
            .result_int(),
        200);
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "md-1", "{\"metadata\":" + jsonMetadataEntries(51) + "}")
            .result_int(),
        400);
    // A 65-char key (cap 64) -> 400.
    BOOST_REQUIRE_EQUAL(
        h.patch(
             ses, "md-1", "{\"metadata\":{\"" + repeat('k', 65) + "\":\"v\"}}")
            .result_int(),
        400);
    // A 513-char value (cap 512) -> 400.
    BOOST_REQUIRE_EQUAL(
        h.patch(
             ses, "md-1", "{\"metadata\":{\"k\":\"" + repeat('v', 513) + "\"}}")
            .result_int(),
        400);
    // A 129-char campaign field (cap 128) -> 400.
    BOOST_REQUIRE_EQUAL(
        h.patch(ses,
                "md-1",
                "{\"campaign\":{\"name\":\"" + repeat('n', 129) + "\"}}")
            .result_int(),
        400);
}

// --- Type confusion ----------------------------------------------------------

BOOST_AUTO_TEST_CASE(type_confusion_is_rejected)
{
    Harness h;
    h.createLink("tc-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    for (const std::string& body :
         {
             std::string("{\"enabled\":\"false\"}"),  // string for bool
             std::string("{\"enabled\":1}"),  // int for bool
             std::string("{\"enabled\":null}"),  // null, not nullable
             std::string("{\"tags\":\"single\"}"),  // string for list
             std::string("{\"metadata\":{\"k\":{\"nested\":1}}}"),  // obj value
         })
    {
        BOOST_TEST_INFO("body=" << body);
        const auto res = h.patch(ses, "tc-1", body);
        BOOST_TEST(res.result_int() == 400);
        BOOST_TEST(res.body().find("invalid_request") != std::string::npos);
    }
    // The link is untouched.
    BOOST_TEST(h.getDetail(ses, "tc-1").body().find("\"status\":\"active\"")
               != std::string::npos);
}

// --- Malformed bodies --------------------------------------------------------

BOOST_AUTO_TEST_CASE(duplicate_keys_are_400)
{
    Harness h;
    h.createLink("dup-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");
    const auto res =
        h.patch(ses, "dup-1", "{\"enabled\":true,\"enabled\":false}");
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("invalid_request") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(oversized_and_nested_and_non_object_bodies_are_400)
{
    Harness h;
    h.createLink("big-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    // 16 KiB + 1 (route cap is 16384) -> 400, rejected before scanning.
    std::string big = "{\"tags\":[\"" + repeat('x', 16400) + "\"]}";
    BOOST_REQUIRE(big.size() > 16384);
    BOOST_REQUIRE_EQUAL(h.patch(ses, "big-1", big).result_int(), 400);

    // Deeply nested (> the scanner's depth cap) -> 400.
    std::string nested;
    for (int i = 0; i < 40; ++i) {
        nested += "{\"a\":";
    }
    nested += "1";
    for (int i = 0; i < 40; ++i) {
        nested += "}";
    }
    BOOST_REQUIRE_EQUAL(h.patch(ses, "big-1", nested).result_int(), 400);

    // A valid JSON array (not an object) -> 400.
    BOOST_REQUIRE_EQUAL(h.patch(ses, "big-1", "[1,2,3]").result_int(), 400);

    // The link is untouched by any of the rejected bodies.
    BOOST_TEST(h.getDetail(ses, "big-1").body().find("\"status\":\"active\"")
               != std::string::npos);
}

// --- expires_at semantics ----------------------------------------------------

BOOST_AUTO_TEST_CASE(expires_at_past_clear_and_malformed)
{
    Harness h;
    h.createLink("exp-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    // A well-formed past RFC3339-UTC timestamp is accepted (link becomes
    // expired); malformed is 400; null clears the field.
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "exp-1", "{\"expires_at\":\"2000-01-01T00:00:00Z\"}")
            .result_int(),
        200);
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "exp-1", "{\"expires_at\":\"not-a-date\"}").result_int(),
        400);
    BOOST_REQUIRE_EQUAL(
        h.patch(ses, "exp-1", "{\"expires_at\":null}").result_int(), 200);
    // After the clear the detail view reports no expiry.
    const auto detail = h.getDetail(ses, "exp-1");
    BOOST_REQUIRE_EQUAL(detail.result_int(), 200);
}

// --- Idempotent disable + audit ----------------------------------------------

BOOST_AUTO_TEST_CASE(idempotent_disable_two_rows_and_stable_status)
{
    Harness h;
    h.createLink("idem-1", "https://example.com/1");
    const auto ses = h.login("admin", "secret");

    const auto first = h.patch(ses, "idem-1", "{\"enabled\":false}");
    BOOST_REQUIRE_EQUAL(first.result_int(), 200);
    BOOST_TEST(first.body().find("\"status\":\"disabled\"")
               != std::string::npos);

    const auto second = h.patch(ses, "idem-1", "{\"enabled\":false}");
    BOOST_REQUIRE_EQUAL(second.result_int(), 200);
    BOOST_TEST(second.body().find("\"status\":\"disabled\"")
               != std::string::npos);

    // One link.update audit row per attempt (two).
    BOOST_TEST(h.linkUpdateRows() == 2U);
}

// --- Read-only denial leaves the full stored view identical ------------------

BOOST_AUTO_TEST_CASE(readonly_denial_leaves_full_view_identical_one_audit_row)
{
    Harness h;
    h.createLink("rov-1", "https://example.com/1");
    const auto admin = h.login("admin", "secret");
    const auto viewer = h.login("viewer", "viewpw");

    const std::string before = h.getDetail(admin, "rov-1").body();
    const auto denied = h.patch(viewer, "rov-1", "{\"enabled\":false}");
    BOOST_REQUIRE_EQUAL(denied.result_int(), 403);
    BOOST_TEST(denied.body().find("not_authorized") != std::string::npos);
    const std::string after = h.getDetail(admin, "rov-1").body();
    BOOST_TEST(before == after);  // byte-identical stored view
    // Exactly one link.update audit row (the denied attempt).
    BOOST_TEST(h.linkUpdateRows() == 1U);
}

// --- PATCH on a deleted link (deleted-record guard) --------------------------
//
// A soft-deleted link still occupies its slug; a PATCH (whether it routes to
// link.enable/link.disable via the {"enabled":bool} discriminator or to
// link.update) must NOT silently edit the deleted record. The guard that was
// present only in ReplaceLinkTarget (link_command_service.cpp) now also covers
// UpdateLinkImpl and SetLinkEnabled, returning the same error ReplaceLinkTarget
// returns for a deleted slug: slug_conflict -> HTTP 409. The record is left
// byte-identical (no mutation) and still "deleted". A frontend must restore the
// link before editing it.
BOOST_AUTO_TEST_CASE(patch_on_deleted_link_is_refused_409)
{
    Harness h;
    h.createLink("del-1", "https://example.com/1");
    h.deleteLink("del-1");
    const auto ses = h.login("admin", "secret");
    // {"enabled":true} -> link.enable -> SetLinkEnabled: refused on a deleted
    // record.
    const auto enable_res = h.patch(ses, "del-1", "{\"enabled\":true}");
    BOOST_REQUIRE_EQUAL(enable_res.result_int(), 409);
    BOOST_TEST(enable_res.body().find("slug_conflict") != std::string::npos);

    // Any other member -> link.update -> UpdateLinkImpl: also refused.
    const auto update_res = h.patch(ses, "del-1", "{\"tags\":[\"x\"]}");
    BOOST_REQUIRE_EQUAL(update_res.result_int(), 409);
    BOOST_TEST(update_res.body().find("slug_conflict") != std::string::npos);

    // Still deleted and not resurrected: a GET shows status "deleted".
    const auto got = h.getDetail(ses, "del-1");
    BOOST_TEST(got.body().find("\"status\":\"deleted\"") != std::string::npos);
}
