#define BOOST_TEST_MODULE admin_url_pairs_concurrency_test
#include <atomic>
#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <thread>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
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

// Test type: integration (concurrency).
// Scenario: the admin url-pairs list (admin thread) runs concurrently with the
// public side creating/reading links against the SAME process-wide link store
// (ADR 0004 §1 - the admin listener runs on its own thread). Proves the shared
// store / registry are safe under concurrent admin-read + public-write/read.
// Boundaries: a loop of creates/reads vs a loop of list requests; repeated.
// On failure first check: the link-store thread-safety notes
// (repository_link_store.hpp, in_memory_metadata_repository.hpp) and
// AdminCommandEndpoints.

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

commands::CallerContext localAdmin()
{
    commands::CallerContext caller;
    caller.principal = "test";
    caller.control_set = ControlSet::Admin;
    caller.transport = "test";
    return caller;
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
    // The admin runtime (serves the url-pairs list) and a separate public
    // runtime (the "public side" create/read), BOTH over the same backend - so
    // they share the one process-wide link store, exactly as production does.
    std::shared_ptr<composition::CommandRuntime> admin_runtime;
    std::shared_ptr<composition::CommandRuntime> public_runtime;
    std::optional<admin::AdminRouter> router;

    Harness()
    {
        createSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        config.admin.csrf_key = k_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        // This test deliberately hammers one session far past any reasonable
        // per-session list limit, so disable the throttle here (it is exercised
        // by 10_admin_list_rate_limit_test).
        config.admin.admin_list_rate_limit = 0;

        composition::CommandRuntimeOptions admin_opts;
        admin_opts.admin = admin::AdminRuntimeServices {&broker};
        admin_runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, admin_opts));
        public_runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(
                config, backend, composition::CommandRuntimeOptions {}));
        router.emplace(admin::AdminRouterBuilder::buildAdminRouter(
            svc, composition::shareRegistry(admin_runtime), config.admin));
    }

    std::string login()
    {
        bhttp::request<bhttp::string_body> r {
            bhttp::verb::post, "/admin/api/v1/auth/login", 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = "{\"username\":\"admin\",\"password\":\"secret\"}";
        r.prepare_payload();
        const auto res = router->dispatch(r, config, false, std::nullopt);
        const auto header = res[bhttp::field::set_cookie];
        const std::string s(header.data(), header.size());
        const std::string key = "admin_session=";
        const auto pos = s.find(key);
        const auto start = pos + key.size();
        const auto end = s.find(';', start);
        return s.substr(start, end - start);
    }

    bhttp::response<bhttp::string_body> listUrlPairs(const std::string& token)
    {
        bhttp::request<bhttp::string_body> r {
            bhttp::verb::get,
            "/admin/api/v1/url-pairs?page=1&page_size=50",
            11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        r.set(bhttp::field::cookie, "admin_session=" + token);
        return router->dispatch(r, config, false, std::nullopt);
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(admin_list_concurrent_with_public_create_and_read)
{
    Harness h;
    const std::string token = h.login();

    constexpr int k_creates = 200;
    std::atomic<bool> writer_failed {false};
    std::atomic<bool> writer_done {false};

    // Public side: create then immediately read-back each link.
    std::thread writer(
        [&]
        {
            const commands::CallerContext caller = localAdmin();
            for (int i = 0; i < k_creates; ++i) {
                commands::args_builder create_args;
                create_args.add_string(
                    "target_url", "https://example.com/" + std::to_string(i));
                create_args.add_string("slug", "conc-" + std::to_string(i));
                commands::CommandRequest create;
                create.v = 1;
                create.id = "w";
                create.command = "link.create";
                create.args_json = create_args.str();
                if (!h.public_runtime->registry->execute(caller, create).ok) {
                    writer_failed = true;
                    return;
                }

                commands::args_builder get_args;
                get_args.add_string("slug", "conc-" + std::to_string(i));
                commands::CommandRequest get;
                get.v = 1;
                get.id = "r";
                get.command = "link.get";
                get.args_json = get_args.str();
                if (!h.public_runtime->registry->execute(caller, get).ok) {
                    writer_failed = true;
                    return;
                }
            }
            writer_done = true;
        });

    // Admin side: hammer the url-pairs list while the writer runs, then a few
    // more after it finishes. Every response must be a well-formed 200 page
    // envelope (the list never crashes or tears on the shared store). Yield
    // each iteration so the writer makes progress and the reader observes the
    // total climbing (otherwise the admin loop can starve the writer and pass
    // vacuously).
    int list_calls = 0;
    std::set<long long> observed_totals;
    while (!writer_done.load() || list_calls < 50) {
        const auto res = h.listUrlPairs(token);
        BOOST_REQUIRE_EQUAL(res.result_int(), 200);
        BOOST_REQUIRE(res.body().find("\"items\":[") != std::string::npos);
        const auto p_total = res.body().find("\"total\":");
        BOOST_REQUIRE(p_total != std::string::npos);
        observed_totals.insert(std::stoll(res.body().substr(p_total + 8)));
        ++list_calls;
        std::this_thread::yield();
        if (list_calls > 50000) {
            break;  // safety valve; never reached in practice
        }
    }

    writer.join();
    BOOST_TEST(!writer_failed.load());
    // The writer actually finished all of its creates, and the reader saw the
    // shared store change under it (at least two distinct totals), so neither
    // side passed vacuously.
    BOOST_TEST(writer_done.load());
    BOOST_TEST(observed_totals.size() >= 2U);

    // Final consistency: all created links are visible.
    const auto final_list = h.listUrlPairs(token);
    BOOST_REQUIRE_EQUAL(final_list.result_int(), 200);
    BOOST_TEST(final_list.body().find("\"total\":") != std::string::npos);

    commands::args_builder count_args;
    count_args.add_string("q", "conc-");
    count_args.add_int("limit", 1);
    commands::CommandRequest count;
    count.v = 1;
    count.id = "c";
    count.command = "link.list";
    count.args_json = count_args.str();
    const auto counted =
        h.admin_runtime->registry->execute(localAdmin(), count);
    BOOST_REQUIRE(counted.ok);
    BOOST_TEST(
        counted.result_json.find("\"total\":" + std::to_string(k_creates))
        != std::string::npos);
}
