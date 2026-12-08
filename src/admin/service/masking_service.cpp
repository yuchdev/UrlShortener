#include <algorithm>
#include <array>
#include <chrono>
#include <string>
#include <utility>

#include "url_shortener/admin/service/masking_service.hpp"

#include "url_shortener/admin/service/analytics_value_helpers.hpp"
#include "url_shortener/analytics/click_event.hpp"
#include "url_shortener/analytics/click_event_sanitizer.hpp"
#include "url_shortener/core/utils.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

/**
 * @brief Whether @p name is a known raw fingerprint component name.
 *
 * Raw components (canvas/audio/font/WebGL, incl. their raw-hash variants) are
 * never stored, so this is the defensive denylist @ref
 * MaskingService::stripRawFingerprintComponents removes. It is case-sensitive
 * on the lowercase snake_case names the tracking writer uses; the normalized,
 * allowlisted signals (e.g. `browser_family`, `bot`) are deliberately absent.
 * @param name The signal name to test.
 * @return `true` when @p name is a raw-component name.
 */
bool is_raw_fingerprint_component(const std::string& name)
{
    static const std::array<const char*, 9> raw = {"canvas",
                                                   "canvas_hash",
                                                   "audio",
                                                   "audio_hash",
                                                   "webgl",
                                                   "webgl_hash",
                                                   "font",
                                                   "font_list",
                                                   "fonts"};
    for (const char* candidate : raw) {
        if (name == candidate) {
            return true;
        }
    }
    return false;
}

// to_epoch_seconds() and cap() are shared with the CSV/JSON export path and now
// live in analytics_value_helpers.hpp (single-path principle); pull them into
// this TU's unqualified name lookup.
using detail::cap;
using detail::to_epoch_seconds;

}  // namespace

MaskingService::MaskingService(const PrivacyPolicy& policy)
    : m_policy_(policy)
    , m_click_event_columns_({"event_id",
                              "occurred_at",
                              "status_code",
                              "domain",
                              "referrer",
                              "user_agent"})
{
}

std::string MaskingService::maskIp(const std::string& coarse) const
{
    // The stored value is already the coarse display network (coarsened at
    // ingest), so the display transform is the identity. This method is the one
    // named choke point every IP display routes through: it never returns a
    // full address and never an ip_hash.
    return coarse;
}

void MaskingService::stripRawFingerprintComponents(
    FingerprintSignals& signals) const
{
    signals.erase(
        std::remove_if(signals.begin(),
                       signals.end(),
                       [](const storage::FingerprintSignal& signal)
                       { return is_raw_fingerprint_component(signal.name); }),
        signals.end());
}

bool MaskingService::isSuppressed(IdentityField /*field*/) const
{
    // Every IdentityField is a server-side HMAC join key; none is emitted under
    // any role (ADR 0004 §11). Keeping the single return here means the "never
    // emit a hash" decision lives in exactly one place.
    return true;
}

const std::vector<std::string>& MaskingService::clickEventColumns() const
{
    return m_click_event_columns_;
}

const PrivacyPolicy& MaskingService::policy() const noexcept
{
    return m_policy_;
}

void appendMaskedClickEventJson(std::string* out,
                                const MaskingService& masking,
                                const analytics::ClickEvent& event,
                                std::size_t max_field_length,
                                const std::string* slug_label)
{
    if (out == nullptr) {
        return;
    }
    *out += "{";
    bool first = true;
    for (const std::string& column : masking.clickEventColumns()) {
        if (!first) {
            *out += ",";
        }
        first = false;
        *out += jsonString(column);
        *out += ":";
        if (column == "event_id") {
            *out += jsonString(event.event_id);
        }
        else if (column == "occurred_at") {
            *out += std::to_string(to_epoch_seconds(event.occurred_at));
        }
        else if (column == "status_code") {
            *out += std::to_string(event.status_code);
        }
        else if (column == "domain") {
            // Attacker-controlled: control-stripped then length-capped.
            *out += jsonString(
                cap(analytics::ClickEventSanitizer::StripControl(event.domain),
                    max_field_length));
        }
        else if (column == "referrer") {
            // Attacker-controlled: origin-only reduction then length-capped.
            *out += jsonString(cap(
                analytics::ClickEventSanitizer::ReduceReferrer(event.referrer),
                max_field_length));
        }
        else if (column == "user_agent") {
            // Attacker-controlled: control-stripped then length-capped.
            *out += jsonString(cap(
                analytics::ClickEventSanitizer::StripControl(event.user_agent),
                max_field_length));
        }
        else {
            // Unreachable: the column allowlist is closed. Emit an empty string
            // rather than a hash — no unknown column can carry one.
            *out += jsonString(std::string());
        }
    }
    // A slug label is NOT an allowlisted column; it is appended only for a
    // slug-less export (subtask 02) to name each row's link. The live
    // analytics.link_events read passes nullptr, so its output is unchanged.
    if (slug_label != nullptr) {
        *out += ",\"slug\":";
        *out += jsonString(*slug_label);
    }
    *out += "}";
}

}  // namespace admin
}  // namespace url_shortener
