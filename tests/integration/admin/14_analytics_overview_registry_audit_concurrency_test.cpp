#define BOOST_TEST_MODULE \
    admin_analytics_overview_registry_audit_concurrency_test
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/analytics/click_event.hpp"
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
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

// Test type: integration (analytics.overview over the one admin command
// registry). Scenario: the command is registered ONLY into an admin runtime,
// never a public one (so it is absent from the public registry / command.list /
// generated catalog); a successful read writes NO admin_audit_log row (a read
// emits no AuditRecord); active_url_pairs tracks link
// create/disable/delete/expire and is read from the active-link count; and
// concurrent overview reads taken while click events are inserted into the
// mutex-guarded live click store never return a torn result (series sum always
// equals the totals in the same response), the writer completes, and the reader
// observes at least two distinct totals. On failure first check:
// build_command_runtime admin branch in command_runtime.cpp and
// AdminAnalyticsService::overview.

using namespace url_shortener;

namespace url_shortener
{
namespace storage::memory
{
class InMemoryClickEventRepository;
}
storage::memory::InMemoryClickEventRepository& analyticsClickRepository();
}  // namespace url_shortener

namespace
{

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

analytics::ClickEvent clickAt(long long epoch,
                              const std::string& slug,
                              std::uint16_t status)
{
    analytics::ClickEvent e;
    e.event_id =
        slug + "-" + std::to_string(epoch) + "-" + std::to_string(status);
    e.occurred_at =
        std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
    e.slug = slug;
    e.link_id = "lid-" + slug;
    e.domain = "example.test";
    e.status_code = status;
    return e;
}

/// Parses the first integer following `"<key>":` at or after `from` in @p body.
long long jsonInt(const std::string& body,
                  const std::string& key,
                  std::size_t from = 0)
{
    const std::string needle = "\"" + key + "\":";
    const auto pos = body.find(needle, from);
    BOOST_REQUIRE(pos != std::string::npos);
    return std::stoll(body.substr(pos + needle.size()));
}

/// Sums every `"count":N` in the `series.redirects` array of an overview body.
long long seriesRedirectSum(const std::string& body)
{
    const auto series = body.find("\"series\"");
    BOOST_REQUIRE(series != std::string::npos);
    const auto arr = body.find("\"redirects\":[", series);
    BOOST_REQUIRE(arr != std::string::npos);
    const auto end = body.find(']', arr);
    long long sum = 0;
    std::size_t cur = arr;
    const std::string count = "\"count\":";
    while (true) {
        const auto cpos = body.find(count, cur);
        if (cpos == std::string::npos || cpos > end) {
            break;
        }
        sum += std::stoll(body.substr(cpos + count.size()));
        cur = cpos + count.size();
    }
    return sum;
}

commands::CallerContext adminCaller()
{
    commands::CallerContext c;
    c.principal = "op";
    c.control_set = ControlSet::Admin;
    c.transport = "admin";
    return c;
}

struct AdminRuntimeFixture
{
    soci::session db {soci::sqlite3, ":memory:"};
    UserCredentialsRepository users {db};
    AuthSessionRepository sessions {db};
    PasswordHasher hasher;
    TokenGenerator tokenGen;
    AuthAuditLogRepository audit {db};
    AuthBrokerService broker {
        users, sessions, hasher, tokenGen, audit, std::chrono::hours(8)};
    storage::inmemory::InMemoryAdminAuditRepository auditRepo;
    ServerConfig config;
    app::LinkBackendHandle backend;
    composition::CommandRuntime runtime;

    AdminRuntimeFixture()
    {
        createSchema(db);
        composition::CommandRuntimeOptions opts;
        admin::AdminRuntimeServices services;
        services.broker = &broker;
        services.audit = &auditRepo;
        opts.admin = services;
        runtime = composition::build_command_runtime(config, backend, opts);
    }

    commands::CommandResponse run(const std::string& command,
                                  const std::string& args_json)
    {
        commands::CommandRequest request;
        request.v = 1;
        request.id = "t-1";
        request.command = command;
        request.args_json = args_json;
        return runtime.registry->execute(adminCaller(), request);
    }

    std::string overviewBody(const std::string& slug)
    {
        commands::args_builder args;
        args.add_int("from", 1'700'000'000);
        args.add_int("to", 1'700'003'600);
        args.add_string("bucket", "hour");
        if (!slug.empty()) {
            args.add_string("slug", slug);
        }
        const commands::CommandResponse res =
            run("analytics.overview", args.str());
        BOOST_REQUIRE(res.ok);
        return res.result_json;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(overview_absent_from_public_registry_present_in_admin)
{
    AdminRuntimeFixture admin;
    // The admin runtime exposes the command...
    BOOST_TEST(admin.runtime.registry->find("analytics.overview") != nullptr);

    // ...but a public runtime (no admin options) never registers it, so it is
    // absent from the public registry, command.list, and the generated catalog.
    ServerConfig public_config;
    app::LinkBackendHandle public_backend;
    composition::CommandRuntimeOptions public_opts;  // no admin
    composition::CommandRuntime public_runtime =
        composition::build_command_runtime(
            public_config, public_backend, public_opts);
    BOOST_TEST(public_runtime.registry->find("analytics.overview") == nullptr);
    bool listed = false;
    for (const commands::CommandDescriptor* d : public_runtime.registry->list())
    {
        if (d->name == "analytics.overview") {
            listed = true;
        }
    }
    BOOST_TEST(!listed);
}

BOOST_AUTO_TEST_CASE(successful_read_writes_no_admin_audit_row)
{
    AdminRuntimeFixture admin;
    const std::string body = admin.overviewBody("");
    BOOST_TEST(body.find("\"totals\"") != std::string::npos);

    // A read command emits no AuditRecord, so the unified trail stays empty.
    storage::AdminAuditQuery query;
    storage::AdminAuditPage page;
    std::string err;
    BOOST_REQUIRE(admin.auditRepo.query(query, &page, &err));
    BOOST_TEST(page.total == 0u);
}

BOOST_AUTO_TEST_CASE(active_url_pairs_tracks_link_lifecycle)
{
    AdminRuntimeFixture admin;

    auto active = [&]() -> long long
    {
        const std::string body = admin.overviewBody("");
        const auto totals = body.find("\"totals\"");
        return jsonInt(body, "active_url_pairs", totals);
    };

    const long long base =
        active();  // other suites may share the process store

    auto create =
        [&](const std::string& slug, const std::optional<std::string>& expires)
    {
        commands::args_builder a;
        a.add_string("target_url", "https://example.com/" + slug);
        a.add_string("slug", slug);
        if (expires) {
            a.add_string("expires_at", *expires);
        }
        const auto res = admin.run("link.create", a.str());
        BOOST_REQUIRE_MESSAGE(res.ok, "link.create failed for " + slug);
    };

    create("ovw14-a", std::nullopt);
    create("ovw14-b", std::nullopt);
    create("ovw14-c", std::nullopt);
    BOOST_TEST(active() == base + 3);

    // Disable one (enabled=false) -> no longer active.
    commands::args_builder disable;
    disable.add_string("slug", "ovw14-b");
    disable.add_bool("enabled", false);
    BOOST_REQUIRE(admin.run("link.update", disable.str()).ok);
    BOOST_TEST(active() == base + 2);

    // Soft-delete one -> no longer active.
    commands::args_builder del;
    del.add_string("slug", "ovw14-c");
    BOOST_REQUIRE(admin.run("link.delete", del.str()).ok);
    BOOST_TEST(active() == base + 1);

    // An already-expired link is created but never counted as active.
    create("ovw14-exp", std::string("2000-01-01T00:00:00Z"));
    BOOST_TEST(active() == base + 1);
}

BOOST_AUTO_TEST_CASE(concurrent_reads_never_see_a_torn_result)
{
    AdminRuntimeFixture admin;
    const std::string slug = "ovw14-concurrency";
    constexpr int k_events = 60;

    // The reader observes an empty state before the writer runs.
    const std::string before = admin.overviewBody(slug);
    const auto before_totals = before.find("\"totals\"");
    BOOST_TEST(jsonInt(before, "redirects", before_totals) == 0);

    std::atomic<bool> done {false};
    std::thread writer(
        [&]()
        {
            for (int i = 0; i < k_events; ++i) {
                analyticsClickRepository().InsertBatch(
                    {clickAt(1'700'000'100 + i, slug, 302)});
                std::this_thread::yield();
            }
            done.store(true);
        });

    std::set<long long> totals_seen;
    totals_seen.insert(0);  // the pre-writer observation
    while (!done.load()) {
        const std::string body = admin.overviewBody(slug);
        const auto totals = body.find("\"totals\"");
        const long long redirects = jsonInt(body, "redirects", totals);
        // No torn result: within one response the series always sums to totals.
        BOOST_TEST(seriesRedirectSum(body) == redirects);
        totals_seen.insert(redirects);
    }
    writer.join();

    // The writer completed: the final total is exactly the inserted count.
    const std::string after = admin.overviewBody(slug);
    const auto after_totals = after.find("\"totals\"");
    const long long final_redirects = jsonInt(after, "redirects", after_totals);
    BOOST_TEST(final_redirects == static_cast<long long>(k_events));
    BOOST_TEST(seriesRedirectSum(after) == final_redirects);
    totals_seen.insert(final_redirects);

    // The reader observed at least two distinct totals across the run.
    BOOST_TEST(totals_seen.size() >= 2u);
}
