#define BOOST_TEST_MODULE admin_export_analytics_parity_test
#include <string>
#include <utility>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"

// Test type: integration (export.analytics == live analytics read parity, the
//   Task 08.0 edge-bucket overcount fix).
// Scenario: with two redirects of one link in the SAME hour bucket and the
//   requested range starting BETWEEN them (so the range edge falls inside the
//   bucket), the aggregate export must count only the events inside [from, to]
//   — exactly what GET /analytics/overview counts for the same range/bucket —
//   not every event of the overlapping bucket. Asserted with and without a slug
//   filter, for csv and json, that the export's per-bucket + summed `redirects`
//   equal the overview's totals/series.
// Boundaries: a from edge mid-bucket, a to edge mid-bucket, slug vs slug-less,
//   csv vs json.
// On failure first check: run_analytics_export in export_commands.cpp (the
//   per-bucket sub-read must be clamped to [from, to+1), using bucket.count).

using namespace exporttest;

namespace
{

// The hour bucket the two redirects share; its aligned start is BEFORE `from`.
constexpr long long k_event_one = 1'700'000'000;  // 800 s into the hour
constexpr long long k_event_two = 1'700'000'003;  // 3 s later, same hour
constexpr long long k_from = 1'700'000'001;  // between the two events
constexpr long long k_to = 1'700'000'100;  // after both, same hour

///< Reads the first non-negative integer that follows @p key in @p text from
///< @p from; returns -1 when @p key is absent.
long long intAfter(const std::string& text,
                   const std::string& key,
                   std::size_t from = 0)
{
    const auto pos = text.find(key, from);
    if (pos == std::string::npos) {
        return -1;
    }
    std::size_t i = pos + key.size();
    bool neg = false;
    if (i < text.size() && text[i] == '-') {
        neg = true;
        ++i;
    }
    long long value = 0;
    bool any = false;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
        value = value * 10 + (text[i] - '0');
        any = true;
        ++i;
    }
    if (!any) {
        return -1;
    }
    return neg ? -value : value;
}

///< Pulls the (unescaped) inline `result.data` string out of a job record body.
std::string resultData(const std::string& body)
{
    const auto res = body.find("\"result\":");
    const std::string needle = "\"data\":\"";
    const auto start = body.find(needle, res == std::string::npos ? 0 : res);
    BOOST_REQUIRE(start != std::string::npos);
    std::size_t i = start + needle.size();
    std::string out;
    while (i < body.size() && body[i] != '"') {
        if (body[i] == '\\' && i + 1 < body.size()) {
            const char esc = body[i + 1];
            switch (esc) {
                case 'n':
                    out += '\n';
                    break;
                case 't':
                    out += '\t';
                    break;
                case 'r':
                    out += '\r';
                    break;
                case '"':
                    out += '"';
                    break;
                case '\\':
                    out += '\\';
                    break;
                case '/':
                    out += '/';
                    break;
                default:
                    out += esc;
                    break;
            }
            i += 2;
            continue;
        }
        out += body[i];
        ++i;
    }
    return out;
}

///< The per-bucket `(bucket_start, redirects)` the export produced, parsed from
///< the inline `data` (csv columns, or json objects).
std::vector<std::pair<long long, long long>> exportBuckets(
    const std::string& data, bool csv)
{
    std::vector<std::pair<long long, long long>> out;
    if (csv) {
        std::size_t line = data.find('\n');  // skip the header line
        while (line != std::string::npos && line + 1 < data.size()) {
            const std::size_t begin = line + 1;
            line = data.find('\n', begin);
            const std::string row = data.substr(
                begin,
                line == std::string::npos ? std::string::npos : line - begin);
            if (row.empty()) {
                continue;
            }
            const auto comma1 = row.find(',');
            const auto comma2 = row.find(',', comma1 + 1);
            const long long bucket = std::stoll(row.substr(0, comma1));
            const long long redirects =
                std::stoll(row.substr(comma1 + 1, comma2 - comma1 - 1));
            out.emplace_back(bucket, redirects);
        }
    }
    else {
        std::size_t i = 0;
        for (;;) {
            const long long bucket = intAfter(data, "\"bucket_start\":", i);
            if (bucket < 0) {
                break;
            }
            const auto redir_at =
                data.find("\"redirects\":", data.find("\"bucket_start\":", i));
            const long long redirects =
                intAfter(data, "\"redirects\":", redir_at);
            out.emplace_back(bucket, redirects);
            i = redir_at + 1;
        }
    }
    return out;
}

///< Submits an analytics export and polls it; returns the per-bucket redirects.
std::vector<std::pair<long long, long long>> runExport(
    ExportHarness& h,
    const std::string& format,
    const std::string& slug_clause,
    const std::string& session)
{
    const auto s = h.submit(
        "/admin/api/v1/exports/analytics",
        "{\"format\":\"" + format + "\",\"from\":1700000001,\"to\":1700000100,"
        "\"bucket\":\"hour\"" + slug_clause + "}",
        ExportHarness::caller(ControlSet::Admin), session);
    BOOST_REQUIRE_EQUAL(s.status, 202);
    const auto res =
        h.poll(s.id, ExportHarness::caller(ControlSet::Admin), session);
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    BOOST_REQUIRE(res.body().find("\"state\":\"succeeded\"")
                  != std::string::npos);
    return exportBuckets(resultData(res.body()), format == "csv");
}

///< The overview's (totals.redirects, series buckets) for the same range.
std::pair<long long, std::vector<std::pair<long long, long long>>> overview(
    ExportHarness& h, const std::string& slug_query)
{
    const auto res = h.get(
        "/admin/api/v1/analytics/overview?from=1700000001&to=1700000100"
        "&bucket=hour&timezone=UTC"
            + slug_query,
        ExportHarness::caller(ControlSet::Admin));
    BOOST_REQUIRE_EQUAL(res.result_int(), 200);
    const std::string& body = res.body();
    const auto totals_at = body.find("\"totals\":");
    const long long total = intAfter(body, "\"redirects\":", totals_at);
    // The series only lists buckets with count > 0 are kept by the test; parse
    // every point then filter.
    std::vector<std::pair<long long, long long>> series;
    const auto series_at = body.find("\"series\":");
    std::size_t i = body.find("\"redirects\":", series_at);
    if (i != std::string::npos) {
        i += 1;  // step past the array key
        for (;;) {
            const long long bucket = intAfter(body, "\"bucket_start\":", i);
            if (bucket < 0) {
                break;
            }
            const auto count_at =
                body.find("\"count\":", body.find("\"bucket_start\":", i));
            // Stop if we have left the redirects array (next array/section).
            if (count_at == std::string::npos) {
                break;
            }
            const long long count = intAfter(body, "\"count\":", count_at);
            if (count > 0) {
                series.emplace_back(bucket, count);
            }
            i = count_at + 1;
            // Guard against crossing into the suspicious series.
            const auto next_bucket = body.find("\"bucket_start\":", i);
            const auto susp = body.find("\"suspicious\":", series_at);
            if (next_bucket == std::string::npos
                || (susp != std::string::npos && next_bucket > susp))
            {
                break;
            }
        }
    }
    return {total, series};
}

}  // namespace

BOOST_AUTO_TEST_CASE(export_equals_overview_across_an_edge_bucket)
{
    ExportHarness h;
    const std::string slug = "edge89";
    analyticsClickRepository().InsertBatch(
        {clickAt(k_event_one, slug, 301), clickAt(k_event_two, slug, 404)});

    // Sanity: the overview counts only the one event inside [from, to] (the
    // event before `from` is excluded), NOT both events of the hour bucket.
    const auto with_slug = overview(h, "&slug=" + slug);
    BOOST_TEST(with_slug.first == 1);

    // With a slug filter: export sum + per-bucket equal the overview, csv +
    // json.
    for (const std::string& fmt : {std::string("csv"), std::string("json")}) {
        const auto buckets =
            runExport(h, fmt, ",\"slug\":\"" + slug + "\"", "s-" + fmt);
        long long sum = 0;
        for (const auto& b : buckets) {
            sum += b.second;
        }
        BOOST_TEST(sum == with_slug.first);  // 1, not the buggy 2
        BOOST_TEST(buckets == with_slug.second);  // same per-bucket points
    }

    // Slug-less: both the overview and the export see the same events (these
    // are the only ones in range), so parity holds regardless of other data.
    const auto all = overview(h, "");
    for (const std::string& fmt : {std::string("csv"), std::string("json")}) {
        const auto buckets = runExport(h, fmt, "", "s-all-" + fmt);
        long long sum = 0;
        for (const auto& b : buckets) {
            sum += b.second;
        }
        BOOST_TEST(sum == all.first);
        BOOST_TEST(buckets == all.second);
    }
}
