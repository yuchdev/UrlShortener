#include "url_shortener/admin/service/export_formatter.hpp"

#include "url_shortener/admin/service/analytics_value_helpers.hpp"
#include "url_shortener/admin/service/masking_service.hpp"
#include "url_shortener/analytics/click_event.hpp"
#include "url_shortener/analytics/click_event_sanitizer.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

// to_epoch_seconds() and cap() are shared with the JSON masking path and now
// live in analytics_value_helpers.hpp (single-path principle); pull them into
// this TU's unqualified name lookup.
using detail::cap;
using detail::to_epoch_seconds;

/**
 * @brief Whether @p c is a leading character that could start a spreadsheet
 * formula when the cell is opened in Excel/Sheets/LibreOffice.
 */
bool is_formula_lead(char c)
{
    return c == '=' || c == '+' || c == '-' || c == '@' || c == '\t'
        || c == '\r';
}

/**
 * @brief Whether @p value needs RFC-4180 double-quoting (contains a comma,
 * double quote, CR or LF).
 */
bool needs_quoting(const std::string& value)
{
    for (char c : value) {
        if (c == ',' || c == '"' || c == '\r' || c == '\n') {
            return true;
        }
    }
    return false;
}

/**
 * @brief Computes the masked value of one `export.events` column, using the
 * SAME transforms as @ref admin::appendMaskedClickEventJson (single masking
 * path).
 * @param column One name from @ref MaskingService::clickEventColumns.
 * @param event The redirect event.
 * @param max_field_length The hard cap on each untrusted text column.
 * @param[out] numeric Set `true` when the value is a bare integer (not quoted
 * or neutralised); `false` for a text column.
 * @return The column's string value (before CSV quoting/neutralisation).
 */
std::string event_column_value(const std::string& column,
                               const analytics::ClickEvent& event,
                               std::size_t max_field_length,
                               bool* numeric)
{
    *numeric = false;
    if (column == "event_id") {
        return event.event_id;
    }
    if (column == "occurred_at") {
        *numeric = true;
        return std::to_string(to_epoch_seconds(event.occurred_at));
    }
    if (column == "status_code") {
        *numeric = true;
        return std::to_string(event.status_code);
    }
    if (column == "domain") {
        return cap(analytics::ClickEventSanitizer::StripControl(event.domain),
                   max_field_length);
    }
    if (column == "referrer") {
        return cap(
            analytics::ClickEventSanitizer::ReduceReferrer(event.referrer),
            max_field_length);
    }
    if (column == "user_agent") {
        return cap(
            analytics::ClickEventSanitizer::StripControl(event.user_agent),
            max_field_length);
    }
    // Unreachable: the column allowlist is closed. Emit an empty string rather
    // than ever reaching for a hash — no unknown column can carry one.
    return std::string();
}

}  // namespace

std::string exportCsvField(const std::string& value)
{
    // Formula-injection neutralisation FIRST, so the apostrophe lives inside
    // any quotes (G6/T-223): a cell leading with `= + - @`, TAB or CR gets a
    // single leading `'`.
    std::string neutralised;
    neutralised.reserve(value.size() + 3);
    if (!value.empty() && is_formula_lead(value.front())) {
        neutralised.push_back('\'');
    }
    neutralised += value;

    if (!needs_quoting(neutralised)) {
        return neutralised;
    }
    std::string quoted;
    quoted.reserve(neutralised.size() + 2);
    quoted.push_back('"');
    for (char c : neutralised) {
        if (c == '"') {
            quoted.push_back('"');  // double every embedded quote
        }
        quoted.push_back(c);
    }
    quoted.push_back('"');
    return quoted;
}

std::string analyticsCsvHeader()
{
    return "bucket_start,redirects,successful_redirects,failed_redirects,"
           "suspicious\n";
}

std::string analyticsCsvRow(const AnalyticsExportRow& row)
{
    std::string out;
    out += std::to_string(row.bucket_start);
    out.push_back(',');
    out += std::to_string(row.redirects);
    out.push_back(',');
    out += std::to_string(row.successful_redirects);
    out.push_back(',');
    out += std::to_string(row.failed_redirects);
    out.push_back(',');
    out += std::to_string(row.suspicious);
    out.push_back('\n');
    return out;
}

std::string analyticsJsonRow(const AnalyticsExportRow& row)
{
    std::string out = "{\"bucket_start\":";
    out += std::to_string(row.bucket_start);
    out += ",\"redirects\":";
    out += std::to_string(row.redirects);
    out += ",\"successful_redirects\":";
    out += std::to_string(row.successful_redirects);
    out += ",\"failed_redirects\":";
    out += std::to_string(row.failed_redirects);
    out += ",\"suspicious\":";
    out += std::to_string(row.suspicious);
    out += "}";
    return out;
}

std::vector<std::string> eventColumns(const MaskingService& masking,
                                      bool with_slug)
{
    std::vector<std::string> columns = masking.clickEventColumns();
    if (with_slug) {
        columns.push_back("slug");
    }
    return columns;
}

std::string eventsCsvHeader(const MaskingService& masking, bool with_slug)
{
    std::string out;
    bool first = true;
    for (const std::string& column : eventColumns(masking, with_slug)) {
        if (!first) {
            out.push_back(',');
        }
        first = false;
        out += exportCsvField(column);
    }
    out.push_back('\n');
    return out;
}

std::string eventsCsvRow(const MaskingService& masking,
                         const analytics::ClickEvent& event,
                         std::size_t max_field_length,
                         const std::string* slug_label)
{
    std::string out;
    bool first = true;
    for (const std::string& column : masking.clickEventColumns()) {
        if (!first) {
            out.push_back(',');
        }
        first = false;
        bool numeric = false;
        const std::string value =
            event_column_value(column, event, max_field_length, &numeric);
        // A numeric cell (occurred_at/status_code) is a bare integer; a text
        // cell is formula-neutralised + RFC-4180-quoted.
        out += numeric ? value : exportCsvField(value);
    }
    if (slug_label != nullptr) {
        out.push_back(',');
        out += exportCsvField(*slug_label);
    }
    out.push_back('\n');
    return out;
}

}  // namespace admin
}  // namespace url_shortener
