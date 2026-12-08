#pragma once

#include <chrono>
#include <cstddef>
#include <string>

#include "url_shortener/analytics/click_event.hpp"

namespace url_shortener
{
namespace admin
{

/**
 * @brief Small value helpers shared by the two admin analytics projection paths
 * (the JSON masking path in `masking_service.cpp` and the CSV/JSON export path
 * in `export_formatter.cpp`).
 *
 * These were previously duplicated verbatim in both translation units. Hosting
 * the single definition here keeps the "single-path" principle the masking
 * design relies on: every emitted click-event cell is timestamped and
 * length-bounded by exactly one implementation, so the JSON and CSV outputs can
 * never silently diverge. Internal to the admin service layer; not part of any
 * public API.
 */
namespace detail
{

/**
 * @brief Converts an analytics wall-clock timestamp to UTC epoch seconds.
 * @param tp The wall-clock time point to convert.
 * @return The number of whole seconds since the Unix epoch (truncated toward
 * the epoch, matching `duration_cast`).
 */
inline long long to_epoch_seconds(analytics::Timestamp tp)
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               tp.time_since_epoch())
        .count();
}

/**
 * @brief Hard-caps a string to at most @p max_length bytes.
 *
 * A defensive upper bound for a value that reaches the projection before the
 * ingest-time sanitiser could bound it (e.g. a pre-sanitiser stored row). The
 * cut is a raw byte truncation, so a multi-byte UTF-8 sequence at the boundary
 * may be split; the downstream JSON/CSV encoder escapes the result, so a split
 * byte cannot break the output framing.
 * @param value The string to bound.
 * @param max_length The maximum number of bytes to retain.
 * @return @p value unchanged when it is already within @p max_length bytes,
 * otherwise its first @p max_length bytes.
 */
inline std::string cap(const std::string& value, std::size_t max_length)
{
    if (value.size() <= max_length) {
        return value;
    }
    return value.substr(0, max_length);
}

}  // namespace detail
}  // namespace admin
}  // namespace url_shortener
