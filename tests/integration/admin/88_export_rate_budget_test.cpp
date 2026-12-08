#define BOOST_TEST_MODULE admin_export_rate_budget_test
#include <string>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"

// Test type: integration (export POSTs count against the per-session mutation
// budget; concurrency bounded by the JobRunner, T-232/G9).
// Scenario: a burst of export POSTs over one session exhausts the mutation
//   budget and the next is 429 rate_limited; under a generous budget a flood
//   of concurrent submissions only ever answers 202 (accepted) or 503 (busy),
//   never a second silent run or a 5xx.
// Boundaries: exactly-at-budget vs over-budget; queue saturation outcome set.
// On failure first check: AdminCommandEndpoints::runJobRoute allowMutation
// gate,
//   the registry/JobRunner busy response.

using namespace exporttest;

BOOST_AUTO_TEST_CASE(mutation_budget_429s_after_the_burst)
{
    // Tiny mutation budget: the third POST in the window is refused.
    ExportHarness h {true,
                     [](ServerConfig& c)
                     {
                         c.admin.admin_mutation_rate_limit = 2;
                         c.admin.admin_mutation_rate_window_seconds = 3600;
                     }};
    const std::string body =
        "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}";

    const auto a = h.submit("/admin/api/v1/exports/analytics",
                            body,
                            ExportHarness::caller(ControlSet::Admin),
                            "burst");
    const auto b = h.submit("/admin/api/v1/exports/analytics",
                            body,
                            ExportHarness::caller(ControlSet::Admin),
                            "burst");
    const auto c = h.submit("/admin/api/v1/exports/analytics",
                            body,
                            ExportHarness::caller(ControlSet::Admin),
                            "burst");
    BOOST_TEST(a.status == 202);
    BOOST_TEST(b.status == 202);
    BOOST_REQUIRE_EQUAL(c.status, 429);
    BOOST_TEST(c.body.find("rate_limited") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(flood_only_ever_accepts_or_reports_busy)
{
    // Generous budget so the budget is not the limiter here; the JobRunner
    // queue bound is. Every outcome must be a clean 202 or a 503 busy — never a
    // second silent run or an internal error.
    ExportHarness h {true,
                     [](ServerConfig& c)
                     {
                         c.admin.admin_mutation_rate_limit = 1000;
                         c.admin.admin_mutation_rate_window_seconds = 3600;
                     }};
    const std::string body =
        "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}";

    for (int i = 0; i < 40; ++i) {
        const auto s = h.submit("/admin/api/v1/exports/analytics",
                                body,
                                ExportHarness::caller(ControlSet::Admin),
                                "flood");
        const bool accepted = s.status == 202;
        const bool busy =
            s.status == 503 && s.body.find("busy") != std::string::npos;
        BOOST_TEST((accepted || busy));
    }
}
