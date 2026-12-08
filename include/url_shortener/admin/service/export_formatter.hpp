#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace url_shortener
{
namespace analytics
{
struct ClickEvent;
}

namespace admin
{

class MaskingService;

/**
 * @brief One aggregate row of an `export.analytics` result: a time bucket plus
 * its redirect counts (ADR 0004 §6; counts only, no identity PII).
 *
 * The columns mirror the `analytics.overview` series — redirects/successful/
 * failed per bucket plus the suspicious count — so the export carries no field
 * the live overview does not. Every member is a plain count; no untrusted text
 * is present, so the CSV path needs no formula-injection guard for this row (it
 * is applied uniformly regardless; see @ref exportCsvField).
 */
struct AnalyticsExportRow
{
    ///< Bucket start, UTC epoch seconds, aligned to the query bucket width.
    long long bucket_start = 0;

    ///< Total redirect attempts in the bucket.
    std::uint64_t redirects = 0;

    ///< Attempts with a 3xx status in the bucket.
    std::uint64_t successful_redirects = 0;

    ///< `redirects - successful_redirects` in the bucket.
    std::uint64_t failed_redirects = 0;

    ///< Suspicious tracking events in the bucket (`0` until Tasks 05.0/06.0
    ///< populate the identity tables; matches the live overview's zero-state).
    std::uint64_t suspicious = 0;
};

/**
 * @brief Serializes one CSV field: RFC-4180 quoting plus spreadsheet
 * formula-injection neutralisation (G6/T-223, standing req 5).
 *
 * On top of the shipped `format_csv_row` quoting rule (double-quote the field
 * when it contains a comma, double quote, CR or LF, doubling every embedded
 * `"`), this **prepends a single leading apostrophe** `'` when the field's
 * first character is `=`, `+`, `-`, `@`, TAB (0x09) or CR (0x0D), so a crafted
 * referrer/user-agent/tag cannot execute as a formula when the operator opens
 * the export in a spreadsheet. The neutralisation runs **before** quoting, so
 * the apostrophe is inside any quotes. Safe for arbitrary bytes.
 * @param value The raw (already masked/sanitised) field value.
 * @return The serialized, neutralised, RFC-4180-quoted CSV field (no trailing
 * comma or newline).
 */
std::string exportCsvField(const std::string& value);

/**
 * @brief The fixed `export.analytics` CSV header line (terminated by `\n`).
 * @return
 * `"bucket_start,redirects,successful_redirects,failed_redirects,suspicious\n"`.
 */
std::string analyticsCsvHeader();

/**
 * @brief Serializes one @ref AnalyticsExportRow as a CSV row (terminated `\n`).
 * @param row The aggregate row.
 * @return One CSV row; every cell is a bare non-negative integer.
 */
std::string analyticsCsvRow(const AnalyticsExportRow& row);

/**
 * @brief Serializes one @ref AnalyticsExportRow as a JSON object.
 *
 * Emits `{"bucket_start":N,"redirects":N,"successful_redirects":N,
 * "failed_redirects":N,"suspicious":N}` with bare integer values (no untrusted
 * text, so nothing to escape beyond the fixed keys).
 * @param row The aggregate row.
 * @return The JSON object text for one row.
 */
std::string analyticsJsonRow(const AnalyticsExportRow& row);

/**
 * @brief The ordered `export.events` column names: the masking service's
 * redirect-event column allowlist, plus a trailing `slug` only when
 * @p with_slug (the slug-less export, D2).
 *
 * Reads @ref MaskingService::clickEventColumns so the export column set is
 * **exactly** the live `analytics.link_events` projection — `event_id`,
 * `occurred_at`, `status_code`, `domain`, `referrer`, `user_agent` — and can
 * never carry `client_id_hash` or any `*_hash` (T-220/T-222, standing req 2).
 * @param masking The masking service supplying the column allowlist.
 * @param with_slug `true` to append the `slug` label column (slug-less export).
 * @return The ordered column names for the header / per-row serialization.
 */
std::vector<std::string> eventColumns(const MaskingService& masking,
                                      bool with_slug);

/**
 * @brief The `export.events` CSV header line (terminated by `\n`).
 * @param masking The masking service supplying the column allowlist.
 * @param with_slug `true` to include the trailing `slug` column.
 * @return The comma-joined, formula-neutralised column names plus `\n`.
 */
std::string eventsCsvHeader(const MaskingService& masking, bool with_slug);

/**
 * @brief Serializes one redirect event as a CSV row, applying the **same**
 * masking/sanitisation as the live read plus formula-injection neutralisation.
 *
 * Iterates @ref MaskingService::clickEventColumns (so no column outside the
 * allowlist — and therefore no hash — can be emitted), computing each column's
 * value with the identical transforms the JSON path
 * (@ref admin::appendMaskedClickEventJson) uses: `referrer` origin-only
 * (`ClickEventSanitizer::ReduceReferrer`), `domain`/`user_agent`
 * control-stripped, each hard-capped at @p max_field_length. Every text cell is
 * then neutralised + RFC-4180-quoted via @ref exportCsvField; `occurred_at` and
 * `status_code` are bare integers. A trailing `slug` cell is appended only when
 * @p slug_label is non-null (the slug-less export).
 * @param masking The masking service supplying the column allowlist.
 * @param event The redirect event to serialize.
 * @param max_field_length The hard cap applied to each untrusted text column.
 * @param slug_label When non-null, the row's link slug appended as a trailing
 * neutralised cell (slug-less export); when null, no slug cell is emitted.
 * @return One CSV row terminated by `\n`.
 */
std::string eventsCsvRow(const MaskingService& masking,
                         const analytics::ClickEvent& event,
                         std::size_t max_field_length,
                         const std::string* slug_label);

}  // namespace admin
}  // namespace url_shortener
