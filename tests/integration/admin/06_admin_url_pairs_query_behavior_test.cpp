#define BOOST_TEST_MODULE admin_url_pairs_query_behavior_test
#include <boost/test/unit_test.hpp>

#include <chrono>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"

// Test type: integration (admin router over the full auth stack + command
// registry + shared link store).
// Scenario: the behavioural contract of GET /admin/api/v1/url-pairs beyond the
// happy path that 04_admin_url_pairs_list_test covers (ADR 0004 §6/§7, plan C3
// wire format). Percent-decoding exactly once, malformed-escape rejection, `+`
// handling, embedded NUL / CR-LF, the >32-param and over-long-value caps,
// response-shape exactness, page/page_size echo of the clamped request, a page
// beyond the end, total stability across pages, the status default (active
// only) vs status=all, the common security headers + request-id on success and
// error, a response-size sanity check at page_size=500, and a bad Host -> 401.
// Boundaries: q=%0A vs q=%250A (decode-once), q=%G1/%2/% (malformed), q=%00
// (NUL), 33 params, a 500-byte q, page beyond total, page_size=500.
// On failure first check: AdminCommandEndpoints::runListRoute,
// AdminRouter::dispatch (security-header decorate), http::parse_query_string,
// and AdminFilter::parse.

namespace bhttp = boost::beast::http;
using namespace url_shortener;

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
    admin::AdminAuthService svc {broker, limiter, 1000, 60};
    composition::CommandRuntime runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser("admin", hasher.hashPassword("secret"),
                         ControlSet::Admin);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";

        composition::CommandRuntimeOptions opts;
        opts.admin = admin::AdminRuntimeServices {&broker};
        runtime = composition::build_command_runtime(config, backend, opts);
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc, *runtime.registry, config.admin));
    }

    void adminCommand(const std::string& command, commands::args_builder& args)
    {
        commands::CallerContext caller;
        caller.principal = "test";
        caller.control_set = ControlSet::Admin;
        caller.transport = "test";
        commands::CommandRequest req;
        req.v = 1;
        req.id = "setup";
        req.command = command;
        req.args_json = args.str();
        const auto res = runtime.registry->execute(caller, req);
        BOOST_REQUIRE_MESSAGE(res.ok, command + " failed: " + res.error.message);
    }

    void createLink(const std::string& slug, const std::string& url)
    {
        commands::args_builder args;
        args.add_string("target_url", url);
        args.add_string("slug", slug);
        adminCommand("link.create", args);
    }

    void disableLink(const std::string& slug)
    {
        commands::args_builder args;
        args.add_string("slug", slug);
        adminCommand("link.disable", args);
    }

    bhttp::response<bhttp::string_body> dispatch(
        bhttp::request<bhttp::string_body>& req)
    {
        return router->dispatch(req, config, false, std::nullopt);
    }

    static bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                                  const std::string& target,
                                                  const std::string& host
                                                  = "127.0.0.1:9000")
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, host);
        return r;
    }

    std::string login()
    {
        auto r = req(bhttp::verb::post, "/admin/api/v1/auth/login");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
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

    bhttp::response<bhttp::string_body> get(const std::string& token,
                                            const std::string& query,
                                            const std::string& host
                                            = "127.0.0.1:9000")
    {
        auto r = req(bhttp::verb::get, "/admin/api/v1/url-pairs" + query, host);
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return dispatch(r);
    }
};

// Reads the "total":N integer out of a page envelope body.
long long total_of(const std::string& body)
{
    const std::string key = "\"total\":";
    const auto pos = body.find(key);
    BOOST_REQUIRE(pos != std::string::npos);
    return std::stoll(body.substr(pos + key.size()));
}

}  // namespace

// q=%0A decodes once to a newline (a control byte) and is rejected; q=%250A
// decodes once to the printable literal "%0A" and is accepted. A second decode
// would have turned "%0A" into a newline - so acceptance here proves exactly-one
// percent-decode.
BOOST_AUTO_TEST_CASE(percent_decoded_exactly_once)
{
    Harness h;
    const std::string token = h.login();

    const auto control = h.get(token, "?q=%0A");
    BOOST_REQUIRE_EQUAL(control.result_int(), 400);
    BOOST_TEST(control.body().find("invalid_request") != std::string::npos);

    const auto once = h.get(token, "?q=%250A");
    BOOST_REQUIRE_EQUAL(once.result_int(), 200);
}

// A malformed percent escape fails the single decode -> 400 before any command.
BOOST_AUTO_TEST_CASE(malformed_escapes_rejected)
{
    Harness h;
    const std::string token = h.login();
    for (const char* bad : {"?q=%G1", "?q=%2", "?q=%", "?q=%2G"}) {
        const auto res = h.get(token, bad);
        BOOST_TEST(res.result_int() == 400, bad);
    }
}

// `+` decodes to a space (one decode) and the value is accepted.
BOOST_AUTO_TEST_CASE(plus_is_space_and_accepted)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.get(token, "?q=a+b");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
}

// An embedded NUL (%00) never survives decoding -> 400 (CWE truncation guard).
BOOST_AUTO_TEST_CASE(embedded_nul_rejected)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.get(token, "?q=a%00b");
    BOOST_TEST(res.result_int() == 400);
}

// Encoded CR/LF decode to control bytes and are rejected by the filter.
BOOST_AUTO_TEST_CASE(encoded_crlf_rejected)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.get(token, "?q=a%0D%0Ab");
    BOOST_TEST(res.result_int() == 400);
}

// More than 32 query parameters is rejected (CWE-770 work bound) before any
// per-value parsing.
BOOST_AUTO_TEST_CASE(too_many_parameters_rejected)
{
    Harness h;
    const std::string token = h.login();
    std::string query = "?a0=1";
    for (int i = 1; i < 33; ++i) {  // 33 params total
        query += "&a" + std::to_string(i) + "=1";
    }
    const auto res = h.get(token, query);
    BOOST_REQUIRE_EQUAL(res.result_int(), 400);
    BOOST_TEST(res.body().find("invalid_request") != std::string::npos);
}

// An over-long single value (well past the 128-byte free-text cap) is rejected,
// so an over-long raw query cannot slip through as one giant filter value.
BOOST_AUTO_TEST_CASE(over_long_value_rejected)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.get(token, "?q=" + std::string(500, 'a'));
    BOOST_TEST(res.result_int() == 400);
}

// The success envelope has exactly the four wire keys in order, with page and
// page_size echoing the clamped request.
BOOST_AUTO_TEST_CASE(response_shape_and_clamped_echo)
{
    Harness h;
    h.createLink("qbshape-1", "https://example.com/1");
    const std::string token = h.login();
    const auto res = h.get(token, "?page=1&page_size=10000&q=qbshape-");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    const std::string& body = res.body();
    // Exactly items,total,page,page_size in that order.
    const auto p_items = body.find("\"items\":");
    const auto p_total = body.find("\"total\":");
    const auto p_page = body.find("\"page\":");
    const auto p_size = body.find("\"page_size\":");
    BOOST_REQUIRE(p_items != std::string::npos);
    BOOST_TEST(p_items < p_total);
    BOOST_TEST(p_total < p_page);
    BOOST_TEST(p_page < p_size);
    // page_size echoes the clamped 500, page echoes 1.
    BOOST_TEST(body.find("\"page_size\":500") != std::string::npos);
    BOOST_TEST(body.find("\"page\":1") != std::string::npos);
}

// status omitted defaults to active-only (the command default): a disabled link
// is excluded. status=all (Admin) includes it, and total is larger.
BOOST_AUTO_TEST_CASE(status_default_active_only_vs_all)
{
    Harness h;
    h.createLink("qbstatus-active", "https://example.com/a");
    h.createLink("qbstatus-off", "https://example.com/b");
    h.disableLink("qbstatus-off");
    const std::string token = h.login();

    const auto def = h.get(token, "?q=qbstatus-");
    BOOST_REQUIRE_EQUAL(def.result_int(), 200);
    BOOST_TEST(total_of(def.body()) == 1);  // only the active one
    BOOST_TEST(def.body().find("qbstatus-off") == std::string::npos);

    const auto all = h.get(token, "?q=qbstatus-&status=all");
    BOOST_REQUIRE_EQUAL(all.result_int(), 200);
    BOOST_TEST(total_of(all.body()) == 2);
    BOOST_TEST(all.body().find("qbstatus-off") != std::string::npos);
}

// A page beyond the end returns 200 with an empty items array and the true,
// unchanged total; total is stable across pages (independent of offset/limit).
BOOST_AUTO_TEST_CASE(page_beyond_end_and_total_stable)
{
    Harness h;
    for (int i = 0; i < 5; ++i) {
        h.createLink("qbpage-" + std::to_string(i),
                     "https://example.com/" + std::to_string(i));
    }
    const std::string token = h.login();

    const auto first = h.get(token, "?q=qbpage-&page=1&page_size=2");
    BOOST_REQUIRE_EQUAL(first.result_int(), 200);
    BOOST_TEST(total_of(first.body()) == 5);

    const auto beyond = h.get(token, "?q=qbpage-&page=100&page_size=2");
    BOOST_REQUIRE_EQUAL(beyond.result_int(), 200);
    BOOST_TEST(beyond.body().find("\"items\":[]") != std::string::npos);
    BOOST_TEST(total_of(beyond.body()) == 5);  // stable across pages
}

// A page_size=500 request stays a bounded, sane-sized 200 and returns every
// matching row.
BOOST_AUTO_TEST_CASE(response_size_sanity_at_max_page_size)
{
    Harness h;
    for (int i = 0; i < 10; ++i) {
        h.createLink("qbsize-" + std::to_string(i),
                     "https://example.com/" + std::to_string(i));
    }
    const std::string token = h.login();
    const auto res = h.get(token, "?q=qbsize-&page_size=500");
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_TEST(total_of(res.body()) == 10);
    BOOST_TEST(res.body().find("\"page_size\":500") != std::string::npos);
    // Ten small links serialize to well under a megabyte; a runaway body would
    // signal an unbounded page.
    BOOST_TEST(res.body().size() < 1024U * 1024U);
}

// Every response from the route - success and error alike - carries the admin
// security headers, Cache-Control: no-store, a request_id in the body and an
// X-Request-Id header.
BOOST_AUTO_TEST_CASE(security_headers_and_request_id_on_success_and_error)
{
    Harness h;
    h.createLink("qbhdr-1", "https://example.com/1");
    const std::string token = h.login();

    const auto ok = h.get(token, "?q=qbhdr-");
    const auto bad = h.get(token, "?page_size=0");
    BOOST_REQUIRE_EQUAL(ok.result_int(), 200);
    BOOST_REQUIRE_EQUAL(bad.result_int(), 400);

    for (const auto* res : {&ok, &bad}) {
        BOOST_TEST((*res)["X-Content-Type-Options"] == "nosniff");
        BOOST_TEST((*res)["Referrer-Policy"] == "no-referrer");
        BOOST_TEST((*res)["X-Frame-Options"] == "DENY");
        BOOST_TEST((*res)[bhttp::field::cache_control] == "no-store");
        BOOST_TEST(!(*res)["X-Request-Id"].empty());
    }
    // The error envelope carries the request_id field.
    BOOST_TEST(bad.body().find("\"request_id\":") != std::string::npos);
}

// A request whose Host is not an allowed admin authority is refused as
// not_authenticated (DNS-rebinding defence), even with a valid session cookie.
BOOST_AUTO_TEST_CASE(bad_host_is_401)
{
    Harness h;
    const std::string token = h.login();
    const auto res = h.get(token, "?q=x", "evil.example.com:9000");
    BOOST_REQUIRE_EQUAL(res.result_int(), 401);
    BOOST_TEST(res.body().find("not_authenticated") != std::string::npos);
}
