#define BOOST_TEST_MODULE admin_audit_route_test
#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/commands/audit_commands.hpp"
#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/storage/admin_audit_record.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"

// Test type: unit (the bespoke GET /admin/api/v1/audit-log route).
// Scenario: the route accepts EXACTLY the declared parameters (paging, from/to,
//   the five filters) and rejects anything else (incl. sort_by) with 400; it
//   forwards to audit.list and reshapes to the page envelope; a successful read
//   writes exactly ONE bounded audit.read row per session per window (T-198); a
//   wrong method is 405+Allow.
// Boundaries: unknown param, sort_by, inverted from/to, over-cap from, two
// reads
//   in one window, POST method.
// On failure first check: AdminCommandEndpoints::runAuditListRoute in
//   admin_command_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using admin::AdminCommandEndpoints;
using admin::PersistentAuditSink;
using storage::AdminAuditRecord;
using storage::inmemory::InMemoryAdminAuditRepository;

namespace
{

struct Fixture
{
    InMemoryAdminAuditRepository repo;
    std::shared_ptr<PersistentAuditSink> sink =
        std::make_shared<PersistentAuditSink>(
            repo, observability::Logger("test_audit"));
    std::shared_ptr<commands::CommandRegistry> registry =
        std::make_shared<commands::CommandRegistry>();
    ServerConfig config;
    std::shared_ptr<ManualClock> clock =
        std::make_shared<ManualClock>(
            std::chrono::system_clock::from_time_t(1'700'000'000));

    Fixture()
    {
        registry->add(admin::makeAuditListDescriptor(repo));
        // Seed one readable row so a default read returns an item.
        std::string error;
        AdminAuditRecord r;
        r.occurred_at = 1000;
        r.console_user = "admin";
        r.transport = "admin";
        r.action = "user.create";
        r.result = "ok";
        repo.append(r, &error);
    }

    AdminCommandEndpoints build()
    {
        return {registry, config.admin, clock, sink};
    }

    commands::CallerContext admin() const
    {
        commands::CallerContext c;
        c.principal = "op";
        c.control_set = ControlSet::Admin;
        c.transport = "admin";
        return c;
    }

    bhttp::request<bhttp::string_body> req(bhttp::verb method,
                                           const std::string& target) const
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }

    std::size_t auditReadRows()
    {
        storage::AdminAuditQuery q;
        q.action = "audit.read";
        storage::AdminAuditPage page;
        std::string error;
        repo.query(q, &page, &error);
        return page.total;
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(default_read_returns_page_and_writes_one_audit_read_row)
{
    Fixture f;
    auto ep = f.build();
    const auto res =
        ep.dispatch(f.req(bhttp::verb::get, "/admin/api/v1/audit-log"),
                    f.config,
                    false,
                    f.admin(),
                    "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body().find("\"items\"") != std::string::npos);
    BOOST_TEST(res->body().find("\"total\"") != std::string::npos);
    // Exactly one bounded audit.read row recorded for the read.
    BOOST_TEST(f.auditReadRows() == 1U);
}

BOOST_AUTO_TEST_CASE(reading_twice_in_one_window_adds_only_one_audit_read_row)
{
    Fixture f;
    auto ep = f.build();
    for (int i = 0; i < 2; ++i) {
        const auto res =
            ep.dispatch(f.req(bhttp::verb::get, "/admin/api/v1/audit-log"),
                        f.config,
                        false,
                        f.admin(),
                        "s1");
        BOOST_REQUIRE(res.has_value());
        BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    }
    // Bounded: reading the audit log must not flood it (T-198).
    BOOST_TEST(f.auditReadRows() == 1U);
}

BOOST_AUTO_TEST_CASE(unknown_parameter_is_400)
{
    Fixture f;
    auto ep = f.build();
    const auto res =
        ep.dispatch(f.req(bhttp::verb::get, "/admin/api/v1/audit-log?foo=bar"),
                    f.config,
                    false,
                    f.admin(),
                    "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_TEST(res->result_int() == 400);
    // A rejected request (before any command ran) writes no audit.read row.
    BOOST_TEST(f.auditReadRows() == 0U);
}

BOOST_AUTO_TEST_CASE(sort_by_is_rejected_no_client_sort)
{
    Fixture f;
    auto ep = f.build();
    const auto res = ep.dispatch(
        f.req(bhttp::verb::get, "/admin/api/v1/audit-log?sort_by=occurred_at"),
        f.config,
        false,
        f.admin(),
        "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_TEST(res->result_int() == 400);
}

BOOST_AUTO_TEST_CASE(declared_filters_and_paging_are_accepted)
{
    Fixture f;
    auto ep = f.build();
    const std::string target =
        "/admin/api/v1/audit-log?page=1&page_size=10&user=admin&action=user."
        "create&result=ok&target_type=user&target_id=u-1&from=0&to=2000";
    const auto res = ep.dispatch(
        f.req(bhttp::verb::get, target), f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_TEST(res->result_int() == 200);
}

BOOST_AUTO_TEST_CASE(inverted_and_over_cap_range_is_400)
{
    Fixture f;
    auto ep = f.build();
    const auto inverted = ep.dispatch(
        f.req(bhttp::verb::get, "/admin/api/v1/audit-log?from=200&to=100"),
        f.config,
        false,
        f.admin(),
        "s1");
    BOOST_REQUIRE(inverted.has_value());
    BOOST_TEST(inverted->result_int() == 400);

    const auto over_cap = ep.dispatch(
        f.req(bhttp::verb::get, "/admin/api/v1/audit-log?from=9999999999"),
        f.config,
        false,
        f.admin(),
        "s1");
    BOOST_REQUIRE(over_cap.has_value());
    BOOST_TEST(over_cap->result_int() == 400);
}

BOOST_AUTO_TEST_CASE(wrong_method_is_405_with_allow_get)
{
    Fixture f;
    auto ep = f.build();
    const auto res =
        ep.dispatch(f.req(bhttp::verb::post, "/admin/api/v1/audit-log"),
                    f.config,
                    false,
                    f.admin(),
                    "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 405);
    BOOST_TEST(std::string((*res)[bhttp::field::allow]) == "GET");
}
