#pragma once

#include <cstddef>
#include <string>

namespace url_shortener::analytics
{

/**
 * @brief Byte limits and behavior for metadata sanitization. All three
 * limits must be > 0 per `ValidateLimits`.
 */
struct SanitizationLimits
{
    ///< Maximum length, in bytes, of a sanitized `Referer` value;
    ///< longer input is truncated by
    ///< `ClickEventSanitizer::SanitizeReferrer`.
    std::size_t max_referrer_bytes = 512;

    ///< Maximum length, in bytes, of a sanitized `User-Agent` value;
    ///< longer input is truncated by
    ///< `ClickEventSanitizer::SanitizeUserAgent`.
    std::size_t max_user_agent_bytes = 512;

    ///< Maximum length, in bytes, of a sanitized domain value; longer
    ///< input is truncated by `ClickEventSanitizer::SanitizeDomain`.
    std::size_t max_domain_bytes = 255;
};

/**
 * @brief Sanitizes metadata fields by removing control bytes, trimming
 * whitespace, and truncating to a configured byte limit.
 */
class ClickEventSanitizer
{
public:
    /**
     * @brief Sanitizes a raw `Referer` header value for storage.
     * @param input Untrusted raw value.
     * @param limits Supplies `max_referrer_bytes`.
     * @return The @ref ReduceReferrer reduction of @p input - its origin
     * (`scheme://host[:port]`) for an absolute http(s) URL, or the empty string
     * for anything else - truncated to `limits.max_referrer_bytes` bytes.
     * Truncation is byte-based, not UTF-8-aware, so it can cut a multi-byte
     * character in half. A referrer's credentials, path, query string and
     * fragment never reach storage, so a path-borne secret (a password-reset or
     * signed-URL token) cannot be stored (threat model T-160).
     */
    static std::string SanitizeReferrer(const std::string& input,
                                        const SanitizationLimits& limits);

    /**
     * @brief Strips ASCII control bytes and trims surrounding whitespace
     * without applying any length cap.
     *
     * The control-and-trim half of @ref SanitizeReferrer /
     * @ref SanitizeUserAgent / @ref SanitizeDomain, exposed so the admin
     * analytics projections can defensively re-strip control bytes from a
     * row that was stored before ingest-time sanitisation existed (the
     * in-memory store keeps rows across a process; a pre-sanitiser row must
     * never be returned with a raw TAB/CR/LF/NUL/DEL). Callers that need a
     * length bound apply their own cap afterwards.
     *
     * C1 handling (Task 04.0 carry-over): a raw byte in `0x80..0x9F` is removed
     * ONLY when it is a lone/invalid byte (a C1 control or stray continuation),
     * never when it is a genuine continuation byte of a well-formed UTF-8
     * multi-byte sequence. The function walks the input as UTF-8: a lead byte
     * followed by the correct number of `0x80..0xBF` continuation bytes is kept
     * verbatim (so legitimate non-ASCII text, including a properly-encoded C1
     * code point such as `0xC2 0x85`, is preserved), while a lone `0x80..0x9F`
     * byte outside any such sequence is dropped. Other malformed high bytes
     * (`0xA0..0xBF` lone, invalid leads) are left as-is to keep the change
     * narrow — full UTF-8 validation/normalisation is out of scope here.
     * @param input Untrusted raw value.
     * @return @p input with every byte `< 0x20` and `0x7F` removed, every
     * lone/invalid `0x80..0x9F` byte removed, and leading/trailing whitespace
     * trimmed.
     */
    static std::string StripControl(const std::string& input);

    /**
     * @brief Reduces a referrer to its origin (`scheme://host[:port]`) for an
     * absolute http(s) URL, dropping everything else.
     *
     * The single, shared referrer-reduction rule used at BOTH ingest (via
     * @ref SanitizeReferrer, before the value is enqueued on the redirect
     * path's analytics hook) and on every admin/browse output path that
     * exposes a stored referrer (so rows persisted before this rule existed are
     * reduced on read, and the two sites can never drift). Rationale: the PATH
     * is dropped along with the userinfo/query/fragment because a path can
     * itself carry a secret (a password-reset or signed-URL token such as
     * `/reset/<token>`), so storing or displaying it would leak it (threat
     * model T-160). Steps, all linear, regex-free and non-throwing:
     * 1. Remove every byte `<= 0x20` (control bytes and spaces) and DEL.
     * 2. Keep only an absolute URL whose scheme (before `://`, lower-cased) is
     *    `http` or `https`; otherwise return the empty string.
     * 3. Take the authority (just after `://` to the first `/`, `?` or `#`),
     *    drop any userinfo through the LAST `@` (so `https://a:b@c@host/p`
     *    becomes `https://host`), and discard the path/query/fragment.
     * 4. Keep `host[:port]`: the host lower-cased (ASCII letters only;
     * non-ASCII IDN bytes and a trailing dot are left as received), an IPv6
     * literal in brackets preserved (`http://[::1]:8080/x` ->
     * `http://[::1]:8080`), the port left verbatim (default ports are not
     * elided). A missing/empty host, a host of only dots, or a non-numeric port
     * yields the empty string.
     *
     * Any value that is not an absolute http(s) URL with a non-empty valid host
     * (scheme-less tokens, `android-app://x`, `about:blank`, `data:`, bare
     * words) is dropped to the empty string, which every output surface treats
     * as "direct / none". No length cap is applied here; callers cap for their
     * own context.
     * @param input Untrusted raw referrer value.
     * @return The origin `scheme://host[:port]` for an absolute http(s) URL, or
     * the empty string for anything else.
     */
    static std::string ReduceReferrer(const std::string& input);

    /**
     * @brief Sanitizes a raw `User-Agent` header value.
     * @param input Untrusted raw value.
     * @param limits Supplies `max_user_agent_bytes`.
     * @return `input` with ASCII control bytes removed, whitespace
     * trimmed, then truncated to `limits.max_user_agent_bytes` bytes (see
     * the UTF-8 caveat on `SanitizeReferrer`).
     */
    static std::string SanitizeUserAgent(const std::string& input,
                                         const SanitizationLimits& limits);

    /**
     * @brief Sanitizes a raw `Host`/domain value.
     * @param input Untrusted raw value.
     * @param limits Supplies `max_domain_bytes`.
     * @return `input` with ASCII control bytes removed, whitespace
     * trimmed, then truncated to `limits.max_domain_bytes` bytes (see the
     * UTF-8 caveat on `SanitizeReferrer`).
     */
    static std::string SanitizeDomain(const std::string& input,
                                      const SanitizationLimits& limits);

    /**
     * @brief Checks that `limits` is usable (no zero-length limit that
     * would truncate every value to empty).
     * @param limits Limits to check.
     * @return `true` if `max_referrer_bytes`, `max_user_agent_bytes`, and
     * `max_domain_bytes` are all > 0; `false` otherwise.
     */
    static bool ValidateLimits(const SanitizationLimits& limits);

private:
    /**
     * @brief Shared implementation for the `Sanitize*` methods: strips
     * ASCII control bytes (`< 0x20` or `0x7F`), trims leading/trailing
     * whitespace, then truncates to `max_bytes`.
     * @param input Untrusted raw value.
     * @param max_bytes Maximum output length in bytes.
     * @return The sanitized, possibly-truncated string.
     */
    static std::string SanitizeCommon(const std::string& input,
                                      std::size_t max_bytes);
};

}  // namespace url_shortener::analytics
