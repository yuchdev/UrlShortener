#pragma once

#include <string>

#include "url_shortener/fingerprint/i_fingerprint_pro_client.hpp"

namespace url_shortener
{
namespace fingerprint
{
namespace testing
{

/**
 * @brief A fixture-backed @ref IFingerprintProClient fake (test-only; never
 * compiled into `url_shortener_common`).
 *
 * Drives the Fingerprint Pro verification seam entirely from local JSON fixtures
 * under `tests/fixtures/fingerprints/` — **no outbound socket or HTTP client is
 * constructed** (T-216 / standing requirement 15). @ref verify maps a
 * `request_id` to the fixture file `pro_verification_<request_id>.json`; a
 * missing file is reported as a transport error (`false`).
 */
class FixtureFingerprintProClient : public IFingerprintProClient
{
public:
    /**
     * @brief Constructs the fake over a fixtures directory.
     * @param fixtures_dir Directory holding `pro_verification_<id>.json`
     * fixtures. Copied; must name a readable directory for `verify` to succeed.
     */
    explicit FixtureFingerprintProClient(std::string fixtures_dir);

    /**
     * @brief Loads and parses `pro_verification_<request_id>.json`.
     * @param request_id Selects the fixture file (e.g. `ok` / `error`).
     * @param[out] out Receives the parsed verification; must be non-null.
     * @param[out] error If non-null and the fixture is missing/unparseable,
     * receives a values-free reason.
     * @return `true` when the fixture loaded and parsed (verified or not);
     * `false` on a missing/unreadable/malformed fixture or null @p out.
     */
    bool verify(const std::string& request_id,
                FingerprintProVerification* out,
                std::string* error) override;

private:
    ///< The fixtures directory holding the verification JSON files.
    std::string m_fixtures_dir;
};

}  // namespace testing
}  // namespace fingerprint
}  // namespace url_shortener
