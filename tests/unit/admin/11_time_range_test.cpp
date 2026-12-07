#define BOOST_TEST_MODULE admin_time_range_test
#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

#include <boost/beast/http.hpp>

#include "url_shortener/admin/query/time_range.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/http/query_params.hpp"

// Test type: unit (pure query-primitive parsing).
// Scenario: the shared analytics time window (ADR 0004 §5/§7) - hour|day|week
// buckets (minute dropped), 366-day cap, from<=to, IANA timezone syntax.
// Boundaries: from>to, span 366 days (ok) vs 367 days (rejected), minute bucket,
// bad timezone, lone from.
// On failure first check: TimeRange::parse / isValidTimezoneName in
// time_range.cpp.

namespace bhttp = boost::beast::http;
using url_shortener::admin::isValidTimezoneName;
using url_shortener::admin::k_admin_max_range_seconds;
using url_shortener::admin::TimeRange;
using url_shortener::http::query_param;

namespace
{

bhttp::request<bhttp::string_body> makeReq()
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::get,
                                          "/admin/api/v1/analytics/overview", 11};
    r.set(bhttp::field::host, "127.0.0.1:9000");
    return r;
}

struct Parsed
{
    bool ok = false;
    TimeRange range;
    bhttp::response<bhttp::string_body> error;
};

Parsed run(const std::vector<query_param>& params)
{
    ::ServerConfig config;
    const auto req = makeReq();
    Parsed out;
    out.ok = TimeRange::parse(params, req, config, false, &out.range,
                              &out.error);
    return out;
}

}  // namespace

BOOST_AUTO_TEST_CASE(absent_is_ok_and_not_present)
{
    const auto r = run({});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(!r.range.present);
    BOOST_TEST(r.range.bucket.empty());
}

BOOST_AUTO_TEST_CASE(valid_range_and_bucket)
{
    const auto r =
        run({{"from", "1000"}, {"to", "2000"}, {"bucket", "day"}});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.range.present);
    BOOST_TEST(r.range.from == 1000);
    BOOST_TEST(r.range.to == 2000);
    BOOST_TEST(r.range.bucket == "day");
}

BOOST_AUTO_TEST_CASE(buckets_hour_day_week_accepted_minute_rejected)
{
    BOOST_TEST(run({{"bucket", "hour"}}).ok);
    BOOST_TEST(run({{"bucket", "day"}}).ok);
    BOOST_TEST(run({{"bucket", "week"}}).ok);
    const auto minute = run({{"bucket", "minute"}});
    BOOST_TEST(!minute.ok);
    BOOST_TEST(minute.error.result_int() == 400);
}

BOOST_AUTO_TEST_CASE(from_after_to_rejected)
{
    const auto r = run({{"from", "2000"}, {"to", "1000"}});
    BOOST_TEST(!r.ok);
    BOOST_TEST(r.error.result_int() == 400);
}

BOOST_AUTO_TEST_CASE(span_cap_boundary)
{
    // Exactly 366 days is allowed.
    const auto ok = run({{"from", "0"},
                         {"to", std::to_string(k_admin_max_range_seconds)}});
    BOOST_TEST(ok.ok);
    // One second over is rejected.
    const auto over =
        run({{"from", "0"},
             {"to", std::to_string(k_admin_max_range_seconds + 1)}});
    BOOST_TEST(!over.ok);
}

BOOST_AUTO_TEST_CASE(lone_from_rejected)
{
    BOOST_TEST(!run({{"from", "1000"}}).ok);
    BOOST_TEST(!run({{"to", "1000"}}).ok);
}

BOOST_AUTO_TEST_CASE(timezone_syntax)
{
    BOOST_TEST(isValidTimezoneName("Europe/Amsterdam"));
    BOOST_TEST(isValidTimezoneName("UTC"));
    BOOST_TEST(isValidTimezoneName("Etc/GMT+2"));
    BOOST_TEST(!isValidTimezoneName(""));
    BOOST_TEST(!isValidTimezoneName("/leading"));
    BOOST_TEST(!isValidTimezoneName("trailing/"));
    BOOST_TEST(!isValidTimezoneName("has space"));
    BOOST_TEST(!isValidTimezoneName("../etc/passwd"));
    BOOST_TEST(!isValidTimezoneName(std::string(65, 'A')));

    std::string control_tz = "evil";
    control_tz.push_back('\x01');
    control_tz += "name";
    const auto r = run({{"timezone", control_tz}});
    BOOST_TEST(!r.ok);
}

BOOST_AUTO_TEST_CASE(valid_timezone_accepted_in_parse)
{
    const auto r = run({{"timezone", "Europe/Amsterdam"}});
    BOOST_REQUIRE(r.ok);
    BOOST_TEST(r.range.timezone == "Europe/Amsterdam");
}
