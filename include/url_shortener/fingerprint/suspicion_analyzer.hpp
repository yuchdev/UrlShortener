#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "url_shortener/fingerprint/fingerprint_envelope.hpp"
#include "url_shortener/fingerprint/risk_score.hpp"

namespace url_shortener
{
namespace fingerprint
{

/**
 * @brief The explicit, caller-assembled input the suspicion analyzer scores
 * (subtask 02).
 *
 * The analyzer performs **no** repository or clock access of its own — the
 * write pipeline (subtask 06) reads the stores once and fills every field, so
 * the analyzer stays deterministic and unit-testable with no backend. All
 * stored counters are the values **before** this event. No raw IP is ever
 * present (only the coarse network string); the user-agent is transient (used
 * only for the client-hint rule, never stored).
 */
struct SuspicionContext
{
    ///< The normalized fingerprint envelope + clamped signals (subtask 01).
    ClientFingerprintEnvelope envelope;

    ///< The request user-agent (transient; drives
    ///< @ref RiskReason::ua_client_hint_inconsistency only; never stored).
    std::string user_agent;

    ///< The origin-only, control-stripped referrer (never a full URL).
    std::string referrer;

    ///< The coarse IP network string (`IdentityHasher::coarsenIp`), never a raw
    ///< address.
    std::string ip_coarse;

    ///< The owning visitor's stored distinct-fingerprint count before this
    ///< event.
    std::uint64_t visitor_known_fingerprint_count = 0;

    ///< The owning visitor's stored distinct-IP count before this event.
    std::uint64_t visitor_known_ip_count = 0;

    ///< The owning visitor's stored regeneration-attempt count before this
    ///< event.
    std::uint64_t visitor_regeneration_attempt_count = 0;

    ///< The owning visitor's stored redirect count before this event.
    std::uint64_t visitor_redirect_count = 0;

    ///< The coarse IP's stored redirect count before this event.
    std::uint64_t ip_redirect_count = 0;

    ///< The fingerprint's stored redirect count before this event.
    std::uint64_t fingerprint_redirect_count = 0;

    ///< Bounded recent-window redirect rate the writer derived for this
    ///< slug/visitor/IP (a small integer; the analyzer never issues the query).
    std::uint32_t recent_redirect_rate = 0;

    ///< Bounded recent-window failed-redirect count the writer derived.
    std::uint32_t recent_failed_redirect_burst = 0;

    ///< Bounded recent-window distinct-link count the writer derived.
    std::uint32_t recent_link_spike = 0;

    ///< `true` when the writer observed a fingerprint regeneration for this
    ///< event (server-observed).
    bool regeneration_detected = false;

    ///< `true` when the writer found the UA and client hints inconsistent.
    bool ua_client_hint_mismatch = false;

    ///< `true` when the writer found the claimed timezone inconsistent with the
    ///< coarse IP geo.
    bool timezone_ip_geo_mismatch = false;
};

/**
 * @brief The analyzer output written server-side onto `current_risk_*` and the
 * `tracking_event` row (subtask 02); never settable by a request field (T-180).
 */
struct SuspicionResult
{
    ///< The summed risk score in `[0,100]`.
    std::uint32_t risk_score = 0;

    ///< The mapped risk level (after the unverified-identity cap).
    RiskLevel risk_level = RiskLevel::low;

    ///< The applicable reasons, in a fixed deterministic order.
    std::vector<RiskReason> risk_reasons;
};

/**
 * @brief The deterministic suspicion rule engine (subtask 02).
 *
 * `evaluate` is a pure function of its @ref SuspicionContext: no hidden state,
 * no randomness, no wall-clock dependence — identical inputs always produce
 * identical output. It runs for **every** fingerprint regardless of provider
 * (including `noop`/`thumbmark`, which carry fewer signals and lower
 * confidence). Rule evaluation (which reasons apply) lives here; point
 * summation and the level mapping live in @ref RiskScore (each independently
 * testable).
 *
 * **Unverified-identity cap (D1 / T-204, binding; close-review H2).** The cap
 * is keyed on VERIFICATION, never the provider label. Any identity that was not
 * genuinely server-verified — `noop`, `thumbmark`, AND a client-asserted
 * `fingerprint_pro` carrying `pro_verified == false` — is unverified: no single
 * client-asserted signal alone may raise the level to `critical`. A `critical`
 * outcome on unverified identity requires at least one server-observed
 * corroborating reason (@ref is_server_observed); with none present the level
 * is clamped to `high`. Only a genuinely verified `fingerprint_pro` result
 * (@ref ClientFingerprintEnvelope::pro_verified `== true`, never this
 * milestone) is exempt. Client-asserted provider-signal rules still contribute
 * points and reasons but cannot by themselves cross the `critical` threshold.
 * The score itself is never clamped; only the level.
 *
 * Stateless after construction and thread-safe.
 */
class SuspicionAnalyzer
{
public:
    /**
     * @brief Constructs the analyzer over the configured level thresholds.
     * @param thresholds The medium/high/critical cut points from
     * `ServerConfig::fingerprint`.
     */
    explicit SuspicionAnalyzer(RiskThresholds thresholds);

    /**
     * @brief Evaluates @p context into a @ref SuspicionResult.
     * @param context The caller-assembled, already-clamped inputs.
     * @return The score, level (after the unverified-identity cap), and the
     * applicable reasons in a fixed order.
     */
    SuspicionResult evaluate(const SuspicionContext& context) const;

private:
    ///< The point table + threshold mapper the analyzer scores through.
    RiskScore m_scorer;
};

}  // namespace fingerprint
}  // namespace url_shortener
