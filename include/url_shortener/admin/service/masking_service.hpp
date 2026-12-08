#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "url_shortener/admin/service/privacy_policy.hpp"
#include "url_shortener/storage/i_fingerprint_repository.hpp"

// Forward declaration: the shared redirect-event row serializer projects an
// `analytics::ClickEvent`, but the header stays free of the analytics include
// so identity handlers that only need the field transforms do not pull it in.
namespace url_shortener
{
namespace analytics
{
struct ClickEvent;
}
}  // namespace url_shortener

namespace url_shortener
{
namespace admin
{

/**
 * @brief The server-side identity fields that @ref MaskingService categorically
 * suppresses from every admin response (ADR 0004 §11; threat model
 * T-168/T-222).
 *
 * Each enumerator names an HMAC join key stored to correlate identity rows. The
 * keys are a server-side implementation detail: they must never appear in any
 * response, error, log, audit row, or URL. @ref MaskingService::isSuppressed
 * returns `true` for every enumerator, so a serializer that routes a field
 * through it always skips that key (absent, not `null`).
 */
enum class IdentityField
{
    ///< The visitor profile's HMAC join key (`visitor_id_hash`).
    visitor_id_hash,
    ///< The fingerprint's HMAC join key (`fingerprint_hash`).
    fingerprint_hash,
    ///< The IP address's HMAC join key (`ip_hash`).
    ip_hash,
    ///< The redirect event's stable per-visitor HMAC (`client_id_hash`).
    client_id_hash,
};

/**
 * @brief A fingerprint's normalized, allowlisted signal list — the envelope
 * @ref MaskingService::stripRawFingerprintComponents defends.
 *
 * An alias of the storage port's signal vector; raw fingerprint components
 * (canvas/audio/font/WebGL) are never stored, so the envelope should already be
 * free of them.
 */
using FingerprintSignals = std::vector<storage::FingerprintSignal>;

/**
 * @brief The one place field suppression, IP display coarsening,
 * raw-fingerprint stripping and redirect-event column selection live (ADR 0004
 * §11; threat model T-221/T-222).
 *
 * Every admin surface that emits identity or redirect-event data routes the
 * field through this service before serialization, so the output never contains
 * a full IP, a raw fingerprint component, or any `*_hash` (including
 * `client_id_hash`). The transforms are **role-independent** — there is no
 * `currentUser`/role branch and no full-IP code path for any role
 * (`ips:read_full` is dropped, ADR 0004 §5). The service is stateless apart
 * from the policy it owns, so it is cheap to copy and safe to share.
 *
 * Lifetime: the service owns a copy of the @ref PrivacyPolicy it is constructed
 * from, so it does not depend on the caller's policy outliving it.
 */
class MaskingService
{
public:
    /**
     * @brief Constructs the masking service over a copy of @p policy.
     * @param policy The non-secret privacy inputs; copied into the service.
     */
    explicit MaskingService(const PrivacyPolicy& policy);

    /**
     * @brief Returns the coarse display network for an IP value already
     * coarsened at ingest (IPv4 `/24`, IPv6 `/48`).
     *
     * The stored value is already the coarse network, so this is the identity
     * transform over it — it is the single, named choke point every IP display
     * path routes through, guaranteeing it is never a full address and never an
     * `ip_hash`.
     * @param coarse The coarse network string from storage (`ip_coarse`).
     * @return @p coarse unchanged (the coarse display network).
     */
    std::string maskIp(const std::string& coarse) const;

    /**
     * @brief Drops any raw fingerprint component (canvas/audio/font/WebGL) from
     * a normalized signal envelope.
     *
     * Raw components are never stored, so this is a defensive strip: it removes
     * any signal whose name is a known raw-component name and leaves the
     * normalized, allowlisted signals untouched.
     * @param[in,out] signals The signal envelope; raw-component entries are
     * erased in place, the remaining order preserved.
     */
    void stripRawFingerprintComponents(FingerprintSignals& signals) const;

    /**
     * @brief Whether an identity field must be OMITTED from the output
     * entirely.
     *
     * The serializer skips the key rather than writing `null` when this returns
     * `true` (absent, not `null`; contract C5, standing requirement 17). Every
     * @ref IdentityField is a server-side HMAC join key, so this returns `true`
     * for every enumerator — there is no role under which a hash is emitted.
     * @param field The identity field to test.
     * @return `true` for every @ref IdentityField (all are suppressed).
     */
    bool isSuppressed(IdentityField field) const;

    /**
     * @brief The allowlisted column names of a serialized redirect-event row,
     * shared by `analytics.link_events` (live) and `export.events` (export,
     * subtask 02).
     *
     * The set is exactly `{event_id, occurred_at, status_code, domain,
     * referrer, user_agent}` in output order. `client_id_hash` and every
     * `*_hash` are ABSENT from the set, so no serializer that consumes it can
     * project a hash (contract C5 single path; threat model T-220/T-222).
     * @return A const reference to the ordered column list; valid for the
     * service's lifetime.
     */
    const std::vector<std::string>& clickEventColumns() const;

    /**
     * @brief The non-secret privacy policy this service was built from (read by
     * the subtask 02 Settings view).
     * @return A const reference to the owned policy.
     */
    const PrivacyPolicy& policy() const noexcept;

private:
    ///< The owned, non-secret privacy inputs (role-independent masking, so the
    ///< transforms never consult it; carried for the Settings view).
    PrivacyPolicy m_policy_;

    ///< The fixed, ordered redirect-event column allowlist (no `*_hash`).
    std::vector<std::string> m_click_event_columns_;
};

/**
 * @brief Appends one masked redirect-event row as a JSON object, projecting the
 * event through **exactly** @ref MaskingService::clickEventColumns in order.
 *
 * The single serializer the live `analytics.link_events` read and the subtask
 * 02 `export.events` export both use, so the two surfaces can never drift
 * (contract C5 single path; threat model T-220/T-222). No `client_id_hash` and
 * no `*_hash` is emitted — the column allowlist omits them. `referrer` is
 * reduced to its origin (`ClickEventSanitizer::ReduceReferrer`); `domain` and
 * `user_agent` are control-stripped; each string column is hard-capped at @p
 * max_field_length so a row persisted before ingest sanitisation existed is
 * still bounded. `occurred_at` is emitted as UTC epoch seconds.
 * @param[out] out The buffer the object is appended to (not cleared).
 * @param masking The masking service supplying the column allowlist.
 * @param event The redirect event to project.
 * @param max_field_length The hard cap applied to each string column.
 * @param slug_label When non-null, a trailing `"slug"` key labelling the row's
 * link (used by a slug-less `export.events`, subtask 02); when null, no `slug`
 * key is emitted, matching the live `analytics.link_events` projection byte for
 * byte.
 */
void appendMaskedClickEventJson(std::string* out,
                                const MaskingService& masking,
                                const analytics::ClickEvent& event,
                                std::size_t max_field_length,
                                const std::string* slug_label = nullptr);

}  // namespace admin
}  // namespace url_shortener
