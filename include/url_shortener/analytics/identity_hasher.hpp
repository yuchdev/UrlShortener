#pragma once

#include <string>

namespace url_shortener
{
namespace analytics
{

/**
 * @brief Derives the domain-separated identity HMAC keys and computes the
 * stored identity hashes (ADR 0004 §12, Task 05.0 ruling 4; threat model
 * T-169/T-177).
 *
 * The three identity hash kinds (visitor, fingerprint, ip) are keyed by
 * **domain-separated** subkeys derived from the existing analytics hash salt
 * (`URL_SHORTENER_ANALYTICS_HASH_SALT`) — there is **no new secret to
 * configure**. Each per-kind subkey is `HMAC(salt, label)` for a fixed label
 * (`urlshortener/identity/{visitor,fingerprint,ip}/v1`), and the stored hash is
 * then `HMAC(subkey, value)`. Domain separation guarantees a `fingerprint_hash`
 * can never equal or correlate with an `ip_hash`, and the identity subkeys
 * never equal the click-events `client_id_hash` key.
 *
 * `ip_hash` must be taken over the **coarse** value (see @ref coarsenIp), so a
 * salt leak reveals at most the `/24` or `/48`, never the host. Raw IPs are
 * never hashed by this type.
 *
 * **The default/empty salt is refused** (T-177/T-169): @ref usable returns
 * `false` when the salt is empty or equal to the built-in development default
 * (`ServerConfig::analytics_client_hash_salt`'s shipped value), and every
 * @ref hash call then returns an empty string. A component that computes an
 * identity hash must check @ref usable and refuse to enable when it is `false`
 * (admin mode already refuses the default salt; Task 06.0's public tracking
 * writer must do the same — recorded cross-task requirement).
 *
 * The salt and the derived subkeys are **never** logged, serialized into any
 * view/export, or placed in `system.info` (treat under `redactSecretValue`;
 * threat model V-4). This type keeps them in private members only.
 *
 * Thread-safety: immutable after construction; `const` methods are safe to call
 * concurrently.
 */
class IdentityHasher
{
public:
    /**
     * @brief The three domain-separated identity hash kinds (ADR 0004 §12).
     */
    enum class Kind
    {
        ///< Per-visitor identifier hash (`visitor_id_hash`), keyed by the
        ///< `urlshortener/identity/visitor/v1` subkey over the provider's
        ///< visitor id.
        visitor,

        ///< Per-fingerprint identifier hash (`fingerprint_hash`), keyed by the
        ///< `urlshortener/identity/fingerprint/v1` subkey over the normalized
        ///< fingerprint value.
        fingerprint,

        ///< Per-IP identifier hash (`ip_hash`), keyed by the
        ///< `urlshortener/identity/ip/v1` subkey over the **coarse** IP network
        ///< string (never the raw address).
        ip
    };

    /**
     * @brief Derives the three domain-separated subkeys from @p salt.
     *
     * The subkeys are computed once and cached; @p salt is retained only to
     * report @ref usable and is never exposed. When @p salt is empty or the
     * built-in development default, @ref usable is `false` and every @ref hash
     * returns empty (the default/empty salt is refused, T-177).
     *
     * @param salt The process analytics hash salt
     * (`ServerConfig::analytics_client_hash_salt`). Copied; never logged.
     */
    explicit IdentityHasher(const std::string& salt);

    /**
     * @brief Whether this hasher may compute identity hashes.
     * @return `false` when the configured salt is empty or the built-in
     * development default (so no weakly-keyed identity hash is ever produced);
     * `true` otherwise.
     */
    bool usable() const;

    /**
     * @brief Computes the stored identity hash of @p value under @p kind's
     * domain-separated subkey: `HMAC(subkey(kind), value)` as a 64-char
     * lowercase hex digest.
     *
     * For @ref Kind::ip, @p value must already be the coarse network string
     * from
     * @ref coarsenIp (this method does not coarsen; the caller is responsible
     * for passing the coarse value so a salt leak never reveals a host).
     *
     * @param kind The identity hash kind selecting the subkey.
     * @param value The already-normalized value to hash (provider visitor id,
     * normalized fingerprint value, or coarse IP network). May be empty.
     * @return The 64-char lowercase-hex HMAC on success; an empty string when
     * @ref usable is `false` or @p value is empty (callers must check
     * @ref usable, not just the empty return, to distinguish the two).
     */
    std::string hash(Kind kind, const std::string& value) const;

    /**
     * @brief Coarsens a textual IP address to its display network (IPv4 `/24`,
     * IPv6 `/48`), the value stored in `ip_coarse` and hashed into `ip_hash`
     * (ADR 0004 §12, Task 05.0 ruling 3; threat model T-169).
     *
     * - IPv4 → the `/24` network with the last octet zeroed, suffixed `/24`
     *   (e.g. `203.0.113.17` → `203.0.113.0/24`).
     * - IPv6 → the `/48` network (the first three hextets kept, the rest
     * zeroed), suffixed `/48` (e.g. `2001:db8:abcd:1234::1` →
     * `2001:db8:abcd::/48`).
     * - An IPv4-mapped IPv6 address (`::ffff:a.b.c.d`) is unwrapped to its IPv4
     *   form and coarsened to `/24`.
     * - Loopback and private/link-local ranges are coarsened by the **same**
     * rule with no special-casing or exemption (they yield a coarse network
     * like any other and are never exempt from hashing).
     *
     * No raw address is ever returned; a malformed/unparseable input yields an
     * empty string (the caller refuses to store it).
     *
     * @param ip The raw textual IP address (IPv4 or IPv6, optionally
     * IPv4-mapped).
     * @return The coarse display network string (`.../24` or `.../48`) on
     * success; an empty string when @p ip is not a valid IP literal.
     */
    static std::string coarsenIp(const std::string& ip);

private:
    /**
     * @brief The raw HMAC-SHA256 of @p data under @p key.
     * @param key The HMAC key bytes.
     * @param data The message bytes.
     * @return The 32 raw digest bytes as a `std::string`.
     */
    static std::string hmacRaw(const std::string& key, const std::string& data);

    ///< `true` when the configured salt is neither empty nor the development
    ///< default, so identity hashes may be computed.
    bool usable_ = false;

    ///< The `urlshortener/identity/visitor/v1` subkey (raw HMAC bytes); secret.
    std::string visitor_key_;

    ///< The `urlshortener/identity/fingerprint/v1` subkey (raw HMAC bytes);
    ///< secret.
    std::string fingerprint_key_;

    ///< The `urlshortener/identity/ip/v1` subkey (raw HMAC bytes); secret.
    std::string ip_key_;
};

}  // namespace analytics
}  // namespace url_shortener
