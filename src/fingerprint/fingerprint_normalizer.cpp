#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "url_shortener/fingerprint/fingerprint_normalizer.hpp"

#include "url_shortener/analytics/click_event_sanitizer.hpp"
#include "url_shortener/commands/json_scan.hpp"

namespace url_shortener
{
namespace fingerprint
{

namespace
{

/// Clamps @p value into the closed interval `[0,1]` (NaN/garbage folds to 0).
double clamp01(double value)
{
    if (!(value > 0.0)) {  // also catches NaN (NaN compares false)
        return 0.0;
    }
    if (value > 1.0) {
        return 1.0;
    }
    return value;
}

/// Strips control bytes and caps @p value to @p max_bytes bytes (byte-based).
std::string strip_and_cap(const std::string& value, std::size_t max_bytes)
{
    std::string out = analytics::ClickEventSanitizer::StripControl(value);
    if (out.size() > max_bytes) {
        out.resize(max_bytes);
    }
    return out;
}

/// Formats a clamped `[0,1]` double as a short decimal string (e.g. `0.95`).
std::string format_unit(double value)
{
    char buffer[32];
    const int written =
        std::snprintf(buffer, sizeof(buffer), "%g", clamp01(value));
    if (written <= 0) {
        return "0";
    }
    return std::string(buffer, static_cast<std::size_t>(written));
}

/// Reads a decoded string member value, or `std::string()` when absent/not a
/// string.
std::string read_string(const std::vector<commands::json_member>& members,
                        std::string_view key)
{
    const commands::json_member* member = commands::find_member(members, key);
    if (member == nullptr || member->kind != commands::json_kind::string) {
        return std::string();
    }
    auto decoded = commands::decode_json_string(member->raw);
    if (!decoded) {
        return std::string();
    }
    return *decoded;
}

/// Reads a boolean member: a JSON boolean, or the number `1`/`0`; defaults
/// `false` when absent or any other shape.
bool read_bool(const std::vector<commands::json_member>& members,
               std::string_view key)
{
    const commands::json_member* member = commands::find_member(members, key);
    if (member == nullptr) {
        return false;
    }
    if (member->kind == commands::json_kind::boolean) {
        return member->raw == "true";
    }
    if (member->kind == commands::json_kind::number) {
        return std::strtod(member->raw.c_str(), nullptr) != 0.0;
    }
    return false;
}

/// Reads a numeric member as a double; defaults `0.0` when absent/not a number.
double read_double(const std::vector<commands::json_member>& members,
                   std::string_view key)
{
    const commands::json_member* member = commands::find_member(members, key);
    if (member == nullptr || member->kind != commands::json_kind::number) {
        return 0.0;
    }
    return std::strtod(member->raw.c_str(), nullptr);
}

/// Reads a numeric member as a `long long`; defaults `0` when absent/not a
/// number.
long long read_ll(const std::vector<commands::json_member>& members,
                  std::string_view key)
{
    const commands::json_member* member = commands::find_member(members, key);
    if (member == nullptr || member->kind != commands::json_kind::number) {
        return 0;
    }
    return std::strtoll(member->raw.c_str(), nullptr, 10);
}

///< Maximum accepted digit count for an integer-valued display signal read by
///< @ref read_integer_text (e.g. `browser_major_version`). Nine decimal digits
///< stay well within a plausible version/count and never overflow the
///< `long long` used to canonicalise them; a longer value is dropped.
constexpr std::size_t k_max_integer_signal_digits = 9;

/// Reads a non-negative integer display signal that a provider may send either
/// as a JSON number (`120`) or as a short digit-only JSON string (`"120"`), and
/// returns it as a single canonical decimal text form (leading zeros stripped),
/// so the stored signal is identical whichever shape the client used.
///
/// Returns an empty string when the member is absent, is neither a number nor a
/// string, is empty, carries a sign/fraction/exponent or any non-digit byte, or
/// has more than @ref k_max_integer_signal_digits digits. This is what lets the
/// `browser_major_version` signal survive the canonical numeric wire form used
/// by the fixtures and `tracking_handlers` (previously a number was read as a
/// string and silently dropped).
std::string read_integer_text(const std::vector<commands::json_member>& members,
                              std::string_view key)
{
    const commands::json_member* member = commands::find_member(members, key);
    if (member == nullptr) {
        return std::string();
    }

    std::string text;
    if (member->kind == commands::json_kind::number) {
        // `raw` is the exact JSON number source text (no surrounding quotes).
        text = member->raw;
    }
    else if (member->kind == commands::json_kind::string) {
        auto decoded = commands::decode_json_string(member->raw);
        if (!decoded) {
            return std::string();
        }
        text = *decoded;
    }
    else {
        return std::string();
    }

    if (text.empty() || text.size() > k_max_integer_signal_digits) {
        return std::string();
    }
    for (const char c : text) {
        // Non-negative integer only: a '-', '.', 'e'/'E' or any non-digit byte
        // drops the signal rather than storing a free-form string.
        if (c < '0' || c > '9') {
            return std::string();
        }
    }
    // Canonicalise ("007" and the number 7 both render as "7").
    return std::to_string(std::strtoll(text.c_str(), nullptr, 10));
}

/// Appends a persisted signal row when the cap has not been reached.
void append_signal(std::vector<NormalizedSignal>& rows,
                   const std::string& name,
                   const std::string& value)
{
    if (rows.size() >= FingerprintNormalizer::k_max_signals) {
        return;
    }
    NormalizedSignal row;
    row.name = name;
    row.value =
        strip_and_cap(value, FingerprintNormalizer::k_max_signal_value_bytes);
    rows.push_back(std::move(row));
}

}  // namespace

bool FingerprintNormalizer::normalize(const ProviderOutcome& outcome,
                                      ClientFingerprintEnvelope* out,
                                      std::string* error) const
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "null_output";
        }
        return false;
    }
    *out = ClientFingerprintEnvelope {};
    out->provider = outcome.provider;
    // Carry the authoritative verification bit so the suspicion analyzer keys
    // its unverified-identity cap on verification, not the provider label
    // (close-review H2 / D1 / T-204). False this milestone (no outbound HTTP).
    out->pro_verified = outcome.pro_verified;

    // The noop provider (or any empty payload) yields a minimal,
    // zero-confidence envelope without parsing (requirement 4). A verified Pro
    // outcome with an empty payload still carries its authoritative identity
    // below.
    const bool has_payload = !outcome.raw_payload.empty();

    std::vector<commands::json_member> members;
    if (has_payload) {
        commands::scan_limits limits;
        limits.max_bytes = 65536;
        limits.max_depth = k_max_json_depth;
        limits.max_members = k_max_json_tokens;
        limits.max_key_len = 128;
        commands::scan_result scan =
            commands::scan_object(outcome.raw_payload, limits);
        if (!scan.ok) {
            // A malformed payload or a bound violation
            // (too_deep/too_many_members /too_large) drops the event; the error
            // is values-free (a scan code) and never echoes any part of the
            // payload.
            if (error != nullptr) {
                *error = scan.error;
            }
            *out = ClientFingerprintEnvelope {};
            return false;
        }
        members = std::move(scan.members);
    }

    // Raw identifier VALUES only (never a hash). Any inbound field whose name
    // ends in `_hash` is never read here, so it can never enter the envelope or
    // become a join key (G1 / T-206). A verified Pro result overrides with the
    // provider's authoritative visitor id.
    std::string visitor_id = read_string(members, "visitor_id");
    if (outcome.pro_verified && !outcome.verified_visitor_id.empty()) {
        visitor_id = outcome.verified_visitor_id;
    }
    out->visitor_id_value = strip_and_cap(visitor_id, k_max_identifier_bytes);
    out->fingerprint_value = strip_and_cap(read_string(members, "fingerprint"),
                                           k_max_identifier_bytes);

    std::string request_id = read_string(members, "request_id");
    if (outcome.pro_verified && !outcome.verified_request_id.empty()) {
        request_id = outcome.verified_request_id;
    }
    out->provider_request_id =
        strip_and_cap(request_id, k_max_identifier_bytes);

    // Effective confidence: a verified Pro result is authoritative; otherwise
    // the parsed confidence is capped by the provider's trust ceiling so an
    // unverified provider can never match a verified one (D1 / T-204).
    const double parsed_confidence =
        clamp01(read_double(members, "confidence"));
    if (outcome.pro_verified) {
        out->confidence = clamp01(outcome.verified_confidence);
    }
    else {
        out->confidence = parsed_confidence < outcome.confidence_ceiling
            ? parsed_confidence
            : outcome.confidence_ceiling;
    }

    out->collected_at = read_ll(members, "collected_at");
    out->collection_duration_ms = read_ll(members, "collection_duration_ms");

    // Typed signal carrier (clamped). Booleans strictly true/false; the three
    // scored ratios clamped to [0,1].
    FingerprintSignals& s = out->signals;
    s.browser_family = strip_and_cap(read_string(members, "browser_family"),
                                     k_max_signal_value_bytes);
    // Accepts a JSON number (the canonical wire form in the fixtures) or a
    // short digit-only string; stored as canonical decimal text (Defect C).
    s.browser_major_version =
        strip_and_cap(read_integer_text(members, "browser_major_version"),
                      k_max_signal_value_bytes);
    s.os_family = strip_and_cap(read_string(members, "os_family"),
                                k_max_signal_value_bytes);
    s.device_class = strip_and_cap(read_string(members, "device_class"),
                                   k_max_signal_value_bytes);
    s.bot = read_bool(members, "bot");
    s.incognito = read_bool(members, "incognito");
    s.vpn = read_bool(members, "vpn");
    s.proxy = read_bool(members, "proxy");
    s.tor = read_bool(members, "tor");
    s.relay = read_bool(members, "relay");
    s.datacenter = read_bool(members, "datacenter");
    s.tampering = read_bool(members, "tampering");
    s.tampering_confidence =
        clamp01(read_double(members, "tampering_confidence"));
    s.anomaly_score = clamp01(read_double(members, "anomaly_score"));
    s.anti_detect_browser = read_bool(members, "anti_detect_browser");
    s.virtual_machine = read_bool(members, "virtual_machine");
    s.developer_tools = read_bool(members, "developer_tools");

    // Persisted rows: project onto the fixed 18-name allowlist (ADR 0004 §12),
    // each value StripControl-ed and length-capped, at most k_max_signals rows.
    // Off-allowlist names were never read and so are never persisted.
    std::vector<NormalizedSignal>& rows = out->persisted_signals;
    const auto boolean_text = [](bool v) -> std::string
    { return v ? "1" : "0"; };
    if (!s.browser_family.empty()) {
        append_signal(rows, "browser_family", s.browser_family);
    }
    if (!s.browser_major_version.empty()) {
        append_signal(rows, "browser_major_version", s.browser_major_version);
    }
    if (!s.os_family.empty()) {
        append_signal(rows, "os_family", s.os_family);
    }
    if (!s.device_class.empty()) {
        append_signal(rows, "device_class", s.device_class);
    }
    append_signal(rows, "confidence", format_unit(out->confidence));
    append_signal(rows, "bot", boolean_text(s.bot));
    append_signal(rows, "incognito", boolean_text(s.incognito));
    append_signal(rows, "vpn", boolean_text(s.vpn));
    append_signal(rows, "proxy", boolean_text(s.proxy));
    append_signal(rows, "tor", boolean_text(s.tor));
    append_signal(rows, "relay", boolean_text(s.relay));
    append_signal(rows, "datacenter", boolean_text(s.datacenter));
    append_signal(rows, "tampering", boolean_text(s.tampering));
    append_signal(
        rows, "tampering_confidence", format_unit(s.tampering_confidence));
    append_signal(rows, "anomaly_score", format_unit(s.anomaly_score));
    append_signal(
        rows, "anti_detect_browser", boolean_text(s.anti_detect_browser));
    append_signal(rows, "virtual_machine", boolean_text(s.virtual_machine));
    append_signal(rows, "developer_tools", boolean_text(s.developer_tools));

    return true;
}

}  // namespace fingerprint
}  // namespace url_shortener
