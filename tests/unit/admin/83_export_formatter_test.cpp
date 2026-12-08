#define BOOST_TEST_MODULE admin_export_formatter
#include <chrono>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/service/export_formatter.hpp"
#include "url_shortener/admin/service/masking_service.hpp"
#include "url_shortener/admin/service/privacy_policy.hpp"
#include "url_shortener/analytics/click_event.hpp"

// Test type: unit (the CSV/JSON export formatter free functions).
// Scenario: exportCsvField neutralises a spreadsheet-formula-leading cell with
// a
//   single leading apostrophe ON TOP of RFC-4180 quoting (T-223); the analytics
//   row/header shape is stable; the events CSV columns are exactly
//   MaskingService::clickEventColumns (no *_hash), numeric cells are bare, and
//   a slug label is appended only for a slug-less dump.
// Boundaries: each formula-lead char (= + - @ TAB CR), embedded quote/comma,
//   empty cell, with_slug on/off.
// On failure first check: export_formatter.cpp (exportCsvField /
// event_column_value).

using url_shortener::admin::analyticsCsvHeader;
using url_shortener::admin::analyticsCsvRow;
using url_shortener::admin::AnalyticsExportRow;
using url_shortener::admin::analyticsJsonRow;
using url_shortener::admin::eventsCsvHeader;
using url_shortener::admin::eventsCsvRow;
using url_shortener::admin::exportCsvField;
using url_shortener::admin::MaskingService;
using url_shortener::admin::PrivacyPolicy;
using url_shortener::analytics::ClickEvent;

namespace
{

MaskingService make_masking()
{
    return MaskingService {PrivacyPolicy {PrivacyPolicy::Config {}}};
}

ClickEvent make_event()
{
    ClickEvent event;
    event.event_id = "evt-1";
    event.occurred_at = std::chrono::system_clock::time_point {
        std::chrono::seconds(1700000000)};
    event.slug = "promo";
    event.domain = "example.com";
    event.status_code = 301;
    event.referrer = "https://ref.example.com/path?q=1";
    event.user_agent = "curl/8.0";
    event.client_id_hash = "DEADBEEFHASH";  // must never appear in any output
    return event;
}

}  // namespace

BOOST_AUTO_TEST_CASE(plain_cell_is_passed_through_unquoted)
{
    BOOST_TEST(exportCsvField("example.com") == "example.com");
    BOOST_TEST(exportCsvField("") == "");
}

BOOST_AUTO_TEST_CASE(formula_lead_chars_get_a_leading_apostrophe)
{
    BOOST_TEST(exportCsvField("=cmd()") == "'=cmd()");
    BOOST_TEST(exportCsvField("+1") == "'+1");
    BOOST_TEST(exportCsvField("-2") == "'-2");
    BOOST_TEST(exportCsvField("@x") == "'@x");
    BOOST_TEST(exportCsvField("\tTabbed") == "'\tTabbed");
    BOOST_TEST(exportCsvField("\rCarriage") == std::string("\"'\rCarriage\""));
}

BOOST_AUTO_TEST_CASE(rfc4180_quoting_doubles_embedded_quotes)
{
    BOOST_TEST(exportCsvField("a,b") == std::string("\"a,b\""));
    BOOST_TEST(exportCsvField("he said \"hi\"")
               == std::string("\"he said \"\"hi\"\"\""));
}

BOOST_AUTO_TEST_CASE(formula_neutralisation_combines_with_quoting)
{
    // A field that both leads with a formula char AND needs quoting: the
    // apostrophe lives inside the quotes.
    BOOST_TEST(exportCsvField("=a,b") == std::string("\"'=a,b\""));
}

BOOST_AUTO_TEST_CASE(analytics_header_and_row_are_stable)
{
    BOOST_TEST(analyticsCsvHeader()
               == "bucket_start,redirects,successful_redirects,failed_redirects,"
                  "suspicious\n");
    AnalyticsExportRow row;
    row.bucket_start = 1700000000;
    row.redirects = 10;
    row.successful_redirects = 7;
    row.failed_redirects = 3;
    row.suspicious = 0;
    BOOST_TEST(analyticsCsvRow(row) == "1700000000,10,7,3,0\n");
    BOOST_TEST(analyticsJsonRow(row)
               == "{\"bucket_start\":1700000000,\"redirects\":10,"
                  "\"successful_redirects\":7,\"failed_redirects\":3,"
                  "\"suspicious\":0}");
}

BOOST_AUTO_TEST_CASE(events_csv_columns_match_masking_and_omit_hash)
{
    const MaskingService masking = make_masking();
    const std::string header = eventsCsvHeader(masking, /*with_slug=*/false);
    // Header equals the masking column allowlist, in order, with no hash.
    BOOST_TEST(
        header
        == "event_id,occurred_at,status_code,domain,referrer,user_agent\n");
    BOOST_TEST(header.find("hash") == std::string::npos);

    const ClickEvent event = make_event();
    const std::string row =
        eventsCsvRow(masking, event, 1024, /*slug_label=*/nullptr);
    // No hash leaks into a data row, and numeric cells are bare.
    BOOST_TEST(row.find("DEADBEEFHASH") == std::string::npos);
    BOOST_TEST(row.find("hash") == std::string::npos);
    BOOST_TEST(row.find("1700000000")
               != std::string::npos);  // occurred_at bare
    BOOST_TEST(row.find("301") != std::string::npos);  // status bare
}

BOOST_AUTO_TEST_CASE(slug_less_dump_appends_a_slug_column)
{
    const MaskingService masking = make_masking();
    const std::string header = eventsCsvHeader(masking, /*with_slug=*/true);
    BOOST_TEST(header
               == "event_id,occurred_at,status_code,domain,referrer,user_agent,"
                  "slug\n");

    const ClickEvent event = make_event();
    const std::string label = event.slug;
    const std::string row = eventsCsvRow(masking, event, 1024, &label);
    // Trailing slug cell present.
    BOOST_TEST(row.find(",promo\n") != std::string::npos);
}
