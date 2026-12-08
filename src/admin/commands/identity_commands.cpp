#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "url_shortener/admin/commands/identity_commands.hpp"

#include "url_shortener/admin/service/masking_service.hpp"
#include "url_shortener/admin/service/privacy_policy.hpp"
#include "url_shortener/analytics/click_event_sanitizer.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/core/utils.hpp"
#include "url_shortener/storage/i_fingerprint_repository.hpp"
#include "url_shortener/storage/i_ip_address_repository.hpp"
#include "url_shortener/storage/i_visitor_profile_repository.hpp"
#include "url_shortener/storage/identity_id.hpp"

namespace url_shortener
{
namespace admin
{

namespace
{

using commands::ArgSpec;
using commands::ArgType;
using commands::CommandErrorCode;
using commands::CommandResult;

/**
 * @brief Builds the masking service identity handlers route sensitive fields
 * through (IP coarsening, raw-fingerprint stripping, hash suppression).
 *
 * Masking is role-independent (ADR 0004 §11), so a default @ref PrivacyPolicy
 * is sufficient — the transforms never consult its config. Each descriptor
 * captures one by value, so the single masking path is used everywhere with no
 * wiring through composition.
 * @return A masking service over a default privacy policy.
 */
MaskingService default_masking()
{
    return MaskingService {PrivacyPolicy {PrivacyPolicy::Config {}}};
}

///< The `visitor.list` sort allowlist (mirrors the route's `sort_by`
///< allowlist). The wire value arrives in the `sort` arg (already validated
///< against the route allowlist by the translator); the handler maps it to the
///< enum.
storage::VisitorSortBy sort_by_of(const std::string& value)
{
    if (value == "first_seen_at") {
        return storage::VisitorSortBy::first_seen_at;
    }
    if (value == "redirect_count") {
        return storage::VisitorSortBy::redirect_count;
    }
    if (value == "current_risk_score") {
        return storage::VisitorSortBy::current_risk_score;
    }
    return storage::VisitorSortBy::last_seen_at;
}

/**
 * @brief Formats a confidence value as a compact, always-valid JSON number.
 * @param value The confidence (expected `[0,1]`; a non-finite value renders 0).
 * @return A JSON number string (e.g. `0.87`, `1`, `0`).
 */
std::string format_confidence(double value)
{
    if (!(value == value) || value < 0.0) {  // NaN or negative
        return "0";
    }
    if (value > 1.0) {
        value = 1.0;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4g", value);
    return std::string(buf);
}

/**
 * @brief Builds a failed `CommandResult` with a value-free message.
 */
CommandResult fail(CommandErrorCode code, std::string message)
{
    CommandResult r;
    r.error = commands::make_error(code, std::move(message));
    return r;
}

///< Reusable `offset` ArgSpec (paging).
ArgSpec offset_arg()
{
    ArgSpec a;
    a.name = "offset";
    a.type = ArgType::integer;
    a.min = 0;
    a.max = 1'000'000;
    a.default_value = "0";
    a.doc = "Paging offset.";
    return a;
}

///< Reusable `limit` ArgSpec (paging; 1..500).
ArgSpec limit_arg()
{
    ArgSpec a;
    a.name = "limit";
    a.type = ArgType::integer;
    a.min = 1;
    a.max = 500;
    a.default_value = "50";
    a.doc = "Paging limit (1..500).";
    return a;
}

///< Reusable surrogate `id` ArgSpec (required; 32-hex grammar re-checked by the
///< handler as defense in depth — the `{id}` path token validated it first).
ArgSpec id_arg()
{
    ArgSpec a;
    a.name = "id";
    a.type = ArgType::string;
    a.required = true;
    a.max_length = 32;
    a.doc = "Opaque surrogate id (lowercase 32-hex).";
    return a;
}

/**
 * @brief Reads paging (defaults 0/50) from the args.
 */
void read_paging(const commands::ArgsView& args,
                 std::size_t* offset,
                 std::size_t* limit)
{
    *offset = 0;
    *limit = 50;
    if (const std::optional<long long> o = args.get_int("offset")) {
        *offset = static_cast<std::size_t>(*o < 0 ? 0 : *o);
    }
    if (const std::optional<long long> l = args.get_int("limit")) {
        *limit = static_cast<std::size_t>(*l < 1 ? 1 : *l);
    }
}

/**
 * @brief Serializes a `VisitorProfileView` object (surrogate ids only; no hash;
 * an empty `primary_fingerprint_id` is omitted, never `null` — T-185).
 * @param out The buffer to append the object to.
 * @param v The visitor-profile record.
 */
void append_profile_view(std::string* out,
                         const storage::VisitorProfileRecord& v)
{
    *out += "{\"id\":";
    *out += jsonString(v.id);
    if (!v.primary_fingerprint_id.empty()) {
        *out += ",\"primary_fingerprint_id\":";
        *out += jsonString(v.primary_fingerprint_id);
    }
    *out += ",\"first_seen_at\":";
    *out += std::to_string(v.first_seen_at);
    *out += ",\"last_seen_at\":";
    *out += std::to_string(v.last_seen_at);
    *out += ",\"redirect_count\":";
    *out += std::to_string(v.redirect_count);
    *out += ",\"known_fingerprint_count\":";
    *out += std::to_string(v.known_fingerprint_count);
    *out += ",\"known_ip_count\":";
    *out += std::to_string(v.known_ip_count);
    *out += ",\"regeneration_attempt_count\":";
    *out += std::to_string(v.regeneration_attempt_count);
    *out += ",\"current_risk_score\":";
    *out += std::to_string(v.current_risk_score);
    *out += ",\"current_risk_level\":";
    *out += jsonString(v.current_risk_level);
    *out += "}";
}

/**
 * @brief Handler for `visitor.list`.
 */
CommandResult handle_list(storage::IVisitorProfileRepository& repo,
                          const commands::ArgsView& args)
{
    storage::VisitorListQuery query;
    read_paging(args, &query.offset, &query.limit);
    if (const std::optional<std::string> sort = args.get_string("sort")) {
        query.sort_by = sort_by_of(*sort);
    }
    if (const std::optional<std::string> order = args.get_string("order")) {
        query.descending = (*order != "asc");
    }
    if (const std::optional<std::string> risk = args.get_string("risk_level")) {
        query.risk_level = *risk;
    }

    storage::VisitorListPage page;
    std::string error;
    if (!repo.List(query, &page, &error)) {
        return fail(CommandErrorCode::internal, "visitor list failed");
    }

    std::string items = "[";
    bool first = true;
    for (const storage::VisitorProfileRecord& v : page.items) {
        if (!first) {
            items += ",";
        }
        first = false;
        append_profile_view(&items, v);
    }
    items += "]";

    CommandResult r;
    r.result_json = "{\"items\":" + items
        + ",\"offset\":" + std::to_string(query.offset)
        + ",\"limit\":" + std::to_string(query.limit)
        + ",\"total\":" + std::to_string(page.total) + "}";
    return r;
}

/**
 * @brief Handler for `visitor.get`.
 */
CommandResult handle_get(storage::IVisitorProfileRepository& repo,
                         const commands::ArgsView& args)
{
    const std::optional<std::string> id = args.get_string("id");
    if (!id.has_value() || !storage::isValidIdentityId(*id)) {
        return fail(CommandErrorCode::invalid_field, "id");
    }

    storage::VisitorProfileRecord record;
    bool found = false;
    std::string error;
    if (!repo.GetById(*id, &record, &found, &error)) {
        return fail(CommandErrorCode::internal, "visitor read failed");
    }
    if (!found) {
        return fail(CommandErrorCode::not_found, "visitor not found");
    }

    // The detail view's `related` block reports a count per relation kind
    // (fingerprints/ips/events), and each kind is a distinct COUNT over its own
    // table/predicate, so there is one count-only query per kind — three here,
    // by design, not an N+1 over rows (each is limit 0 → total only, no items).
    const auto related_total = [&](storage::VisitorRelation relation,
                                   std::uint64_t* total) -> bool
    {
        storage::VisitorRelatedPage page;
        std::string err;
        if (!repo.ListRelated(*id, relation, 0, 0, &page, &err)) {
            return false;
        }
        *total = page.total;
        return true;
    };
    std::uint64_t fp_total = 0;
    std::uint64_t ip_total = 0;
    std::uint64_t ev_total = 0;
    if (!related_total(storage::VisitorRelation::fingerprints, &fp_total)
        || !related_total(storage::VisitorRelation::ips, &ip_total)
        || !related_total(storage::VisitorRelation::events, &ev_total))
    {
        return fail(CommandErrorCode::internal, "visitor related read failed");
    }

    std::string out;
    append_profile_view(&out, record);
    // Splice the `related` object into the view object (drop the trailing `}`).
    out.pop_back();
    out += ",\"related\":{\"fingerprints_total\":";
    out += std::to_string(fp_total);
    out += ",\"ips_total\":";
    out += std::to_string(ip_total);
    out += ",\"events_total\":";
    out += std::to_string(ev_total);
    out += "}}";

    CommandResult r;
    r.result_json = std::move(out);
    return r;
}

/**
 * @brief Handler for `visitor.related`.
 */
CommandResult handle_related(storage::IVisitorProfileRepository& repo,
                             const commands::ArgsView& args,
                             const MaskingService& masking)
{
    const std::optional<std::string> id = args.get_string("id");
    if (!id.has_value() || !storage::isValidIdentityId(*id)) {
        return fail(CommandErrorCode::invalid_field, "id");
    }
    const std::optional<std::string> relation = args.get_string("relation");
    if (!relation.has_value()) {
        return fail(CommandErrorCode::invalid_field, "relation");
    }
    storage::VisitorRelation rel = storage::VisitorRelation::events;
    if (*relation == "fingerprints") {
        rel = storage::VisitorRelation::fingerprints;
    }
    else if (*relation == "ips") {
        rel = storage::VisitorRelation::ips;
    }
    else if (*relation == "events") {
        rel = storage::VisitorRelation::events;
    }
    else {
        return fail(CommandErrorCode::invalid_field, "relation");
    }

    std::size_t offset = 0;
    std::size_t limit = 50;
    read_paging(args, &offset, &limit);

    storage::VisitorRelatedPage page;
    std::string error;
    if (!repo.ListRelated(*id, rel, offset, limit, &page, &error)) {
        return fail(CommandErrorCode::internal, "visitor related read failed");
    }

    std::string items = "[";
    bool first = true;
    if (rel == storage::VisitorRelation::fingerprints) {
        for (const storage::RelatedFingerprint& f : page.fingerprints) {
            if (!first) {
                items += ",";
            }
            first = false;
            items += "{\"id\":";
            items += jsonString(f.id);
            items += ",\"provider\":";
            items += jsonString(f.provider);
            items += ",\"confidence\":";
            items += format_confidence(f.confidence);
            items += ",\"last_seen_at\":";
            items += std::to_string(f.last_seen_at);
            items += ",\"current_risk_level\":";
            items += jsonString(f.current_risk_level);
            items += "}";
        }
    }
    else if (rel == storage::VisitorRelation::ips) {
        for (const storage::RelatedIp& ip : page.ips) {
            if (!first) {
                items += ",";
            }
            first = false;
            // IP display routes through the one coarsening choke point (V-8).
            items += "{\"id\":";
            items += jsonString(ip.id);
            items += ",\"ip_coarse\":";
            items += jsonString(masking.maskIp(ip.ip_coarse));
            items += ",\"last_seen_at\":";
            items += std::to_string(ip.last_seen_at);
            items += ",\"current_risk_level\":";
            items += jsonString(ip.current_risk_level);
            items += "}";
        }
    }
    else {
        for (const storage::RelatedEvent& e : page.events) {
            if (!first) {
                items += ",";
            }
            first = false;
            // Referrer: origin-only + control-stripped on output (V-8).
            const std::string referrer =
                analytics::ClickEventSanitizer::StripControl(
                    analytics::ClickEventSanitizer::ReduceReferrer(e.referrer));
            items += "{\"occurred_at\":";
            items += std::to_string(e.occurred_at);
            items += ",\"slug\":";
            items += jsonString(e.slug);
            items += ",\"risk_level\":";
            items += jsonString(e.risk_level);
            items += ",\"referrer\":";
            items += jsonString(referrer);
            items += "}";
        }
    }
    items += "]";

    CommandResult r;
    r.result_json = "{\"items\":" + items + ",\"offset\":"
        + std::to_string(offset) + ",\"limit\":" + std::to_string(limit)
        + ",\"total\":" + std::to_string(page.total) + "}";
    return r;
}

/**
 * @brief Shared boilerplate: an Admin-only (`write`), `sync`, non-mutating
 * identity command descriptor (ADR 0004 §5/§6).
 */
commands::CommandDescriptor make_admin_descriptor(const char* name,
                                                  const char* summary,
                                                  std::vector<ArgSpec> args)
{
    commands::CommandDescriptor d;
    d.name = name;
    d.summary = summary;
    d.args = std::move(args);
    // Admin-only: `write` is the registry value that means "Admin" (T-167); a
    // read-only session is refused `not_authorized` inside the registry.
    d.permission = commands::Permission::write;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = false;
    return d;
}

// ---------------------------------------------------------------------------
// Subtask 02: fingerprint.* and ip.* shared helpers, handlers, descriptors.
// ---------------------------------------------------------------------------

///< Maps a validated `fingerprint.list` sort token to the port enum.
storage::FingerprintSortBy fp_sort_by_of(const std::string& value)
{
    if (value == "first_seen_at") {
        return storage::FingerprintSortBy::first_seen_at;
    }
    if (value == "redirect_count") {
        return storage::FingerprintSortBy::redirect_count;
    }
    if (value == "current_risk_score") {
        return storage::FingerprintSortBy::current_risk_score;
    }
    if (value == "confidence") {
        return storage::FingerprintSortBy::confidence;
    }
    return storage::FingerprintSortBy::last_seen_at;
}

///< Maps a validated `ip.list` sort token to the port enum.
storage::IpSortBy ip_sort_by_of(const std::string& value)
{
    if (value == "first_seen_at") {
        return storage::IpSortBy::first_seen_at;
    }
    if (value == "redirect_count") {
        return storage::IpSortBy::redirect_count;
    }
    if (value == "current_risk_score") {
        return storage::IpSortBy::current_risk_score;
    }
    return storage::IpSortBy::last_seen_at;
}

/**
 * @brief Serializes a `FingerprintView` object (surrogate ids only; no hash; an
 * empty `visitor_profile_id` is omitted, never `null` — T-168/T-185).
 */
void append_fingerprint_view(std::string* out,
                             const storage::FingerprintRecord& f,
                             const MaskingService& masking)
{
    *out += "{\"id\":";
    *out += jsonString(f.id);
    if (!f.visitor_profile_id.empty()) {
        *out += ",\"visitor_profile_id\":";
        *out += jsonString(f.visitor_profile_id);
    }
    *out += ",\"provider\":";
    *out += jsonString(f.provider);
    *out += ",\"confidence\":";
    *out += format_confidence(f.confidence);
    *out += ",\"first_seen_at\":";
    *out += std::to_string(f.first_seen_at);
    *out += ",\"last_seen_at\":";
    *out += std::to_string(f.last_seen_at);
    *out += ",\"redirect_count\":";
    *out += std::to_string(f.redirect_count);
    *out += ",\"current_risk_score\":";
    *out += std::to_string(f.current_risk_score);
    *out += ",\"current_risk_level\":";
    *out += jsonString(f.current_risk_level);
    // The server-side HMAC join keys never leave the process: MaskingService
    // suppresses them, so they are OMITTED (absent, not null) — T-168/T-222.
    // The suppression decision lives only in MaskingService; this is the single
    // structural gate guarding the hash columns on the record.
    if (!masking.isSuppressed(IdentityField::fingerprint_hash)) {
        *out += ",\"fingerprint_hash\":";
        *out += jsonString(f.fingerprint_hash);
    }
    if (!masking.isSuppressed(IdentityField::visitor_id_hash)) {
        *out += ",\"visitor_id_hash\":";
        *out += jsonString(f.visitor_id_hash);
    }
    *out += "}";
}

/**
 * @brief Serializes an `IpView` object (coarse `ip_coarse` + surrogate id only;
 * no `ip_hash`, no full IP — T-168/T-169).
 */
void append_ip_view(std::string* out,
                    const storage::IpRecord& ip,
                    const MaskingService& masking)
{
    *out += "{\"id\":";
    *out += jsonString(ip.id);
    // IP display routes through the one coarsening choke point (never a full
    // address, never ip_hash); the value is already coarse at ingest (T-169).
    *out += ",\"ip_coarse\":";
    *out += jsonString(masking.maskIp(ip.ip_coarse));
    *out += ",\"first_seen_at\":";
    *out += std::to_string(ip.first_seen_at);
    *out += ",\"last_seen_at\":";
    *out += std::to_string(ip.last_seen_at);
    *out += ",\"redirect_count\":";
    *out += std::to_string(ip.redirect_count);
    *out += ",\"current_risk_score\":";
    *out += std::to_string(ip.current_risk_score);
    *out += ",\"current_risk_level\":";
    *out += jsonString(ip.current_risk_level);
    // The server-side HMAC join key never leaves the process: MaskingService
    // suppresses it, so it is OMITTED (absent, not null) — T-168/T-169/T-222.
    if (!masking.isSuppressed(IdentityField::ip_hash)) {
        *out += ",\"ip_hash\":";
        *out += jsonString(ip.ip_hash);
    }
    *out += "}";
}

///< Serializes a related event item (referrer origin-only + control-stripped,
///< V-8).
void append_related_event(std::string* out, const storage::RelatedEvent& e)
{
    const std::string referrer = analytics::ClickEventSanitizer::StripControl(
        analytics::ClickEventSanitizer::ReduceReferrer(e.referrer));
    *out += "{\"occurred_at\":";
    *out += std::to_string(e.occurred_at);
    *out += ",\"slug\":";
    *out += jsonString(e.slug);
    *out += ",\"risk_level\":";
    *out += jsonString(e.risk_level);
    *out += ",\"referrer\":";
    *out += jsonString(referrer);
    *out += "}";
}

///< Serializes a related IP item (`{id, ip_coarse, last_seen_at, risk_level}`);
///< the coarse network routes through MaskingService (never a full IP/hash).
void append_related_ip(std::string* out,
                       const storage::RelatedIp& ip,
                       const MaskingService& masking)
{
    *out += "{\"id\":";
    *out += jsonString(ip.id);
    *out += ",\"ip_coarse\":";
    *out += jsonString(masking.maskIp(ip.ip_coarse));
    *out += ",\"last_seen_at\":";
    *out += std::to_string(ip.last_seen_at);
    *out += ",\"current_risk_level\":";
    *out += jsonString(ip.current_risk_level);
    *out += "}";
}

///< Serializes a related fingerprint item (`{id, provider, confidence, ...}`).
void append_related_fingerprint(std::string* out,
                                const storage::RelatedFingerprint& f)
{
    *out += "{\"id\":";
    *out += jsonString(f.id);
    *out += ",\"provider\":";
    *out += jsonString(f.provider);
    *out += ",\"confidence\":";
    *out += format_confidence(f.confidence);
    *out += ",\"last_seen_at\":";
    *out += std::to_string(f.last_seen_at);
    *out += ",\"current_risk_level\":";
    *out += jsonString(f.current_risk_level);
    *out += "}";
}

/**
 * @brief Handler for `fingerprint.list`.
 */
CommandResult handle_fp_list(storage::IFingerprintRepository& repo,
                             const commands::ArgsView& args,
                             const MaskingService& masking)
{
    storage::FingerprintListQuery query;
    read_paging(args, &query.offset, &query.limit);
    if (const std::optional<std::string> sort = args.get_string("sort")) {
        query.sort_by = fp_sort_by_of(*sort);
    }
    if (const std::optional<std::string> order = args.get_string("order")) {
        query.descending = (*order != "asc");
    }
    if (const std::optional<std::string> provider = args.get_string("provider"))
    {
        query.provider = *provider;
    }
    if (const std::optional<std::string> risk = args.get_string("risk_level")) {
        query.risk_level = *risk;
    }

    storage::FingerprintListPage page;
    std::string error;
    if (!repo.List(query, &page, &error)) {
        return fail(CommandErrorCode::internal, "fingerprint list failed");
    }

    std::string items = "[";
    bool first = true;
    for (const storage::FingerprintRecord& f : page.items) {
        if (!first) {
            items += ",";
        }
        first = false;
        append_fingerprint_view(&items, f, masking);
    }
    items += "]";

    CommandResult r;
    r.result_json = "{\"items\":" + items
        + ",\"offset\":" + std::to_string(query.offset)
        + ",\"limit\":" + std::to_string(query.limit)
        + ",\"total\":" + std::to_string(page.total) + "}";
    return r;
}

/**
 * @brief Handler for `fingerprint.get`.
 */
CommandResult handle_fp_get(storage::IFingerprintRepository& repo,
                            const commands::ArgsView& args,
                            const MaskingService& masking)
{
    const std::optional<std::string> id = args.get_string("id");
    if (!id.has_value() || !storage::isValidIdentityId(*id)) {
        return fail(CommandErrorCode::invalid_field, "id");
    }

    storage::FingerprintRecord record;
    bool found = false;
    std::string error;
    if (!repo.GetById(*id, &record, &found, &error)) {
        return fail(CommandErrorCode::internal, "fingerprint read failed");
    }
    if (!found) {
        return fail(CommandErrorCode::not_found, "fingerprint not found");
    }

    std::vector<storage::FingerprintSignal> signals;
    if (!repo.ListSignals(*id, &signals, &error)) {
        return fail(CommandErrorCode::internal,
                    "fingerprint signals read failed");
    }
    // Defensively strip any raw fingerprint component (canvas/audio/font/WebGL)
    // through the single masking path before serialization. Such components are
    // never stored, so this is normally a no-op over the allowlisted envelope.
    masking.stripRawFingerprintComponents(signals);

    std::string out;
    append_fingerprint_view(&out, record, masking);
    out.pop_back();  // drop the trailing `}` to splice detail members
    // `signals` is ABSENT when none recorded (never null, T-185); the allowlist
    // is enforced by Task 06.0's writer, so what is stored is already coarse.
    if (!signals.empty()) {
        out += ",\"signals\":[";
        bool first = true;
        for (const storage::FingerprintSignal& s : signals) {
            if (!first) {
                out += ",";
            }
            first = false;
            out += "{\"name\":";
            out += jsonString(s.name);
            out += ",\"value\":";
            out += jsonString(s.value);
            out += "}";
        }
        out += "]";
    }
    // `risk_reasons` carries the fingerprint's current reason codes (the fixed
    // allowlisted snake_case labels persisted by Task 06.0's tracking
    // pipeline); always present, empty when the fingerprint has not been scored
    // (T-185).
    out += ",\"risk_reasons\":[";
    bool first_reason = true;
    for (const std::string& reason : record.risk_reasons) {
        if (!first_reason) {
            out += ",";
        }
        first_reason = false;
        out += jsonString(reason);
    }
    out += "]}";

    CommandResult r;
    r.result_json = std::move(out);
    return r;
}

/**
 * @brief Handler for `fingerprint.related`.
 */
CommandResult handle_fp_related(storage::IFingerprintRepository& repo,
                                const commands::ArgsView& args,
                                const MaskingService& masking)
{
    const std::optional<std::string> id = args.get_string("id");
    if (!id.has_value() || !storage::isValidIdentityId(*id)) {
        return fail(CommandErrorCode::invalid_field, "id");
    }
    const std::optional<std::string> relation = args.get_string("relation");
    if (!relation.has_value()) {
        return fail(CommandErrorCode::invalid_field, "relation");
    }
    storage::FingerprintRelation rel = storage::FingerprintRelation::events;
    if (*relation == "ips") {
        rel = storage::FingerprintRelation::ips;
    }
    else if (*relation == "regenerations") {
        rel = storage::FingerprintRelation::regenerations;
    }
    else if (*relation == "events") {
        rel = storage::FingerprintRelation::events;
    }
    else {
        return fail(CommandErrorCode::invalid_field, "relation");
    }

    std::size_t offset = 0;
    std::size_t limit = 50;
    read_paging(args, &offset, &limit);

    storage::FingerprintRelatedPage page;
    std::string error;
    if (!repo.ListRelated(*id, rel, offset, limit, &page, &error)) {
        return fail(CommandErrorCode::internal,
                    "fingerprint related read failed");
    }

    std::string items = "[";
    bool first = true;
    const auto comma = [&]()
    {
        if (!first) {
            items += ",";
        }
        first = false;
    };
    if (rel == storage::FingerprintRelation::ips) {
        for (const storage::RelatedIp& ip : page.ips) {
            comma();
            append_related_ip(&items, ip, masking);
        }
    }
    else if (rel == storage::FingerprintRelation::regenerations) {
        for (const storage::RelatedRegeneration& rg : page.regenerations) {
            comma();
            items += "{\"occurred_at\":";
            items += std::to_string(rg.occurred_at);
            items += "}";
        }
    }
    else {
        for (const storage::RelatedEvent& e : page.events) {
            comma();
            append_related_event(&items, e);
        }
    }
    items += "]";

    CommandResult r;
    r.result_json = "{\"items\":" + items + ",\"offset\":"
        + std::to_string(offset) + ",\"limit\":" + std::to_string(limit)
        + ",\"total\":" + std::to_string(page.total) + "}";
    return r;
}

/**
 * @brief Handler for `ip.list`.
 */
CommandResult handle_ip_list(storage::IIpAddressRepository& repo,
                             const commands::ArgsView& args,
                             const MaskingService& masking)
{
    storage::IpListQuery query;
    read_paging(args, &query.offset, &query.limit);
    if (const std::optional<std::string> sort = args.get_string("sort")) {
        query.sort_by = ip_sort_by_of(*sort);
    }
    if (const std::optional<std::string> order = args.get_string("order")) {
        query.descending = (*order != "asc");
    }
    if (const std::optional<std::string> risk = args.get_string("risk_level")) {
        query.risk_level = *risk;
    }

    storage::IpListPage page;
    std::string error;
    if (!repo.List(query, &page, &error)) {
        return fail(CommandErrorCode::internal, "ip list failed");
    }

    std::string items = "[";
    bool first = true;
    for (const storage::IpRecord& ip : page.items) {
        if (!first) {
            items += ",";
        }
        first = false;
        append_ip_view(&items, ip, masking);
    }
    items += "]";

    CommandResult r;
    r.result_json = "{\"items\":" + items
        + ",\"offset\":" + std::to_string(query.offset)
        + ",\"limit\":" + std::to_string(query.limit)
        + ",\"total\":" + std::to_string(page.total) + "}";
    return r;
}

/**
 * @brief Handler for `ip.get`.
 */
CommandResult handle_ip_get(storage::IIpAddressRepository& repo,
                            const commands::ArgsView& args,
                            const MaskingService& masking)
{
    const std::optional<std::string> id = args.get_string("id");
    if (!id.has_value() || !storage::isValidIdentityId(*id)) {
        return fail(CommandErrorCode::invalid_field, "id");
    }
    storage::IpRecord record;
    bool found = false;
    std::string error;
    if (!repo.GetById(*id, &record, &found, &error)) {
        return fail(CommandErrorCode::internal, "ip read failed");
    }
    if (!found) {
        return fail(CommandErrorCode::not_found, "ip not found");
    }
    std::string out;
    append_ip_view(&out, record, masking);
    CommandResult r;
    r.result_json = std::move(out);
    return r;
}

/**
 * @brief Handler for `ip.related`.
 */
CommandResult handle_ip_related(storage::IIpAddressRepository& repo,
                                const commands::ArgsView& args)
{
    const std::optional<std::string> id = args.get_string("id");
    if (!id.has_value() || !storage::isValidIdentityId(*id)) {
        return fail(CommandErrorCode::invalid_field, "id");
    }
    const std::optional<std::string> relation = args.get_string("relation");
    if (!relation.has_value()) {
        return fail(CommandErrorCode::invalid_field, "relation");
    }
    storage::IpRelation rel = storage::IpRelation::events;
    if (*relation == "fingerprints") {
        rel = storage::IpRelation::fingerprints;
    }
    else if (*relation == "visitors") {
        rel = storage::IpRelation::visitors;
    }
    else if (*relation == "events") {
        rel = storage::IpRelation::events;
    }
    else {
        return fail(CommandErrorCode::invalid_field, "relation");
    }

    std::size_t offset = 0;
    std::size_t limit = 50;
    read_paging(args, &offset, &limit);

    storage::IpRelatedPage page;
    std::string error;
    if (!repo.ListRelated(*id, rel, offset, limit, &page, &error)) {
        return fail(CommandErrorCode::internal, "ip related read failed");
    }

    std::string items = "[";
    bool first = true;
    const auto comma = [&]()
    {
        if (!first) {
            items += ",";
        }
        first = false;
    };
    if (rel == storage::IpRelation::fingerprints) {
        for (const storage::RelatedFingerprint& f : page.fingerprints) {
            comma();
            append_related_fingerprint(&items, f);
        }
    }
    else if (rel == storage::IpRelation::visitors) {
        for (const storage::RelatedVisitor& v : page.visitors) {
            comma();
            items += "{\"id\":";
            items += jsonString(v.id);
            items += ",\"last_seen_at\":";
            items += std::to_string(v.last_seen_at);
            items += ",\"redirect_count\":";
            items += std::to_string(v.redirect_count);
            items += ",\"current_risk_level\":";
            items += jsonString(v.current_risk_level);
            items += "}";
        }
    }
    else {
        for (const storage::RelatedEvent& e : page.events) {
            comma();
            append_related_event(&items, e);
        }
    }
    items += "]";

    CommandResult r;
    r.result_json = "{\"items\":" + items + ",\"offset\":"
        + std::to_string(offset) + ",\"limit\":" + std::to_string(limit)
        + ",\"total\":" + std::to_string(page.total) + "}";
    return r;
}

}  // namespace

commands::CommandDescriptor makeVisitorListDescriptor(
    storage::IVisitorProfileRepository& repo)
{
    ArgSpec sort;
    sort.name = "sort";
    sort.type = ArgType::string;
    sort.max_length = 32;
    sort.doc = "Validated sort field (route allowlist).";
    ArgSpec order;
    order.name = "order";
    order.type = ArgType::string;
    order.max_length = 4;
    order.doc = "Sort direction (`asc`/`desc`).";
    ArgSpec risk;
    risk.name = "risk_level";
    risk.type = ArgType::enumeration;
    risk.enum_values = {"low", "medium", "high", "critical"};
    risk.doc = "Exact-match risk-level filter (enumerated; no free text).";

    commands::CommandDescriptor d = make_admin_descriptor(
        "visitor.list",
        "List visitor profiles (Admin-only; surrogate ids).",
        {offset_arg(),
         limit_arg(),
         std::move(sort),
         std::move(order),
         std::move(risk)});
    storage::IVisitorProfileRepository* r = &repo;
    d.handler = [r](commands::CommandContext&,
                    const commands::ArgsView& args) -> CommandResult
    { return handle_list(*r, args); };
    return d;
}

commands::CommandDescriptor makeVisitorGetDescriptor(
    storage::IVisitorProfileRepository& repo)
{
    commands::CommandDescriptor d = make_admin_descriptor(
        "visitor.get",
        "Get one visitor profile (Admin-only; surrogate id).",
        {id_arg()});
    storage::IVisitorProfileRepository* r = &repo;
    d.handler = [r](commands::CommandContext&,
                    const commands::ArgsView& args) -> CommandResult
    { return handle_get(*r, args); };
    return d;
}

commands::CommandDescriptor makeVisitorRelatedDescriptor(
    storage::IVisitorProfileRepository& repo)
{
    ArgSpec relation;
    relation.name = "relation";
    relation.type = ArgType::enumeration;
    relation.required = true;
    relation.enum_values = {"events", "fingerprints", "ips"};
    relation.doc = "Which relation to traverse (constant per route).";

    commands::CommandDescriptor d = make_admin_descriptor(
        "visitor.related",
        "List a visitor's related events/fingerprints/ips (Admin-only).",
        {id_arg(), std::move(relation), offset_arg(), limit_arg()});
    storage::IVisitorProfileRepository* r = &repo;
    const MaskingService masking = default_masking();
    d.handler = [r, masking](commands::CommandContext&,
                             const commands::ArgsView& args) -> CommandResult
    { return handle_related(*r, args, masking); };
    return d;
}

namespace
{

///< Reusable `sort` ArgSpec (validated against the route allowlist upstream).
ArgSpec sort_arg()
{
    ArgSpec a;
    a.name = "sort";
    a.type = ArgType::string;
    a.max_length = 32;
    a.doc = "Validated sort field (route allowlist).";
    return a;
}

///< Reusable `order` ArgSpec (`asc`/`desc`).
ArgSpec order_arg()
{
    ArgSpec a;
    a.name = "order";
    a.type = ArgType::string;
    a.max_length = 4;
    a.doc = "Sort direction (`asc`/`desc`).";
    return a;
}

///< Reusable exact-match `risk_level` enum ArgSpec.
ArgSpec risk_level_arg()
{
    ArgSpec a;
    a.name = "risk_level";
    a.type = ArgType::enumeration;
    a.enum_values = {"low", "medium", "high", "critical"};
    a.doc = "Exact-match risk-level filter (enumerated; no free text).";
    return a;
}

}  // namespace

commands::CommandDescriptor makeFingerprintListDescriptor(
    storage::IFingerprintRepository& repo)
{
    ArgSpec provider;
    provider.name = "provider";
    provider.type = ArgType::string;
    provider.max_length = 64;
    provider.doc = "Exact-match provider filter (no free text).";

    commands::CommandDescriptor d = make_admin_descriptor(
        "fingerprint.list",
        "List fingerprints (Admin-only; coarse/surrogate ids).",
        {offset_arg(),
         limit_arg(),
         sort_arg(),
         order_arg(),
         std::move(provider),
         risk_level_arg()});
    storage::IFingerprintRepository* r = &repo;
    const MaskingService masking = default_masking();
    d.handler = [r, masking](commands::CommandContext&,
                             const commands::ArgsView& args) -> CommandResult
    { return handle_fp_list(*r, args, masking); };
    return d;
}

commands::CommandDescriptor makeFingerprintGetDescriptor(
    storage::IFingerprintRepository& repo)
{
    commands::CommandDescriptor d = make_admin_descriptor(
        "fingerprint.get",
        "Get one fingerprint with its allowlisted signals (Admin-only).",
        {id_arg()});
    storage::IFingerprintRepository* r = &repo;
    const MaskingService masking = default_masking();
    d.handler = [r, masking](commands::CommandContext&,
                             const commands::ArgsView& args) -> CommandResult
    { return handle_fp_get(*r, args, masking); };
    return d;
}

commands::CommandDescriptor makeFingerprintRelatedDescriptor(
    storage::IFingerprintRepository& repo)
{
    ArgSpec relation;
    relation.name = "relation";
    relation.type = ArgType::enumeration;
    relation.required = true;
    relation.enum_values = {"events", "ips", "regenerations"};
    relation.doc = "Which relation to traverse (constant per route).";

    commands::CommandDescriptor d = make_admin_descriptor(
        "fingerprint.related",
        "List a fingerprint's related events/ips/regenerations (Admin-only).",
        {id_arg(), std::move(relation), offset_arg(), limit_arg()});
    storage::IFingerprintRepository* r = &repo;
    const MaskingService masking = default_masking();
    d.handler = [r, masking](commands::CommandContext&,
                             const commands::ArgsView& args) -> CommandResult
    { return handle_fp_related(*r, args, masking); };
    return d;
}

commands::CommandDescriptor makeIpListDescriptor(
    storage::IIpAddressRepository& repo)
{
    commands::CommandDescriptor d = make_admin_descriptor(
        "ip.list",
        "List IP addresses (Admin-only; coarse `ip_coarse` only).",
        {offset_arg(), limit_arg(), sort_arg(), order_arg(), risk_level_arg()});
    storage::IIpAddressRepository* r = &repo;
    const MaskingService masking = default_masking();
    d.handler = [r, masking](commands::CommandContext&,
                             const commands::ArgsView& args) -> CommandResult
    { return handle_ip_list(*r, args, masking); };
    return d;
}

commands::CommandDescriptor makeIpGetDescriptor(
    storage::IIpAddressRepository& repo)
{
    commands::CommandDescriptor d = make_admin_descriptor(
        "ip.get",
        "Get one IP address (Admin-only; coarse `ip_coarse` only).",
        {id_arg()});
    storage::IIpAddressRepository* r = &repo;
    const MaskingService masking = default_masking();
    d.handler = [r, masking](commands::CommandContext&,
                             const commands::ArgsView& args) -> CommandResult
    { return handle_ip_get(*r, args, masking); };
    return d;
}

commands::CommandDescriptor makeIpRelatedDescriptor(
    storage::IIpAddressRepository& repo)
{
    ArgSpec relation;
    relation.name = "relation";
    relation.type = ArgType::enumeration;
    relation.required = true;
    relation.enum_values = {"events", "fingerprints", "visitors"};
    relation.doc = "Which relation to traverse (constant per route).";

    commands::CommandDescriptor d = make_admin_descriptor(
        "ip.related",
        "List an IP's related events/fingerprints/visitors (Admin-only).",
        {id_arg(), std::move(relation), offset_arg(), limit_arg()});
    storage::IIpAddressRepository* r = &repo;
    d.handler = [r](commands::CommandContext&,
                    const commands::ArgsView& args) -> CommandResult
    { return handle_ip_related(*r, args); };
    return d;
}

}  // namespace admin
}  // namespace url_shortener
