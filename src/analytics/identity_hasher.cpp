#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "url_shortener/analytics/identity_hasher.hpp"

#if defined(_WIN32)
#    include <ws2tcpip.h>
#else
#    include <arpa/inet.h>
#endif

#include <boost/asio/ip/address_v6.hpp>
#include <openssl/evp.h>
#include <openssl/hmac.h>

namespace url_shortener
{
namespace analytics
{

namespace
{

///< The shipped development default for `analytics_client_hash_salt`
///< (`ServerConfig`). Refused for identity hashing so a misconfigured
///< deployment never persists trivially-reversible identity hashes (T-177).
constexpr const char* k_default_dev_salt = "dev-analytics-salt";

///< The fixed domain-separation labels (ADR 0004 §12 / Task 05.0 ruling 4).
///< Each subkey is `HMAC(salt, label)`; the stored hash is `HMAC(subkey,
///< value)`.
constexpr const char* k_label_visitor = "urlshortener/identity/visitor/v1";
constexpr const char* k_label_fingerprint =
    "urlshortener/identity/fingerprint/v1";
constexpr const char* k_label_ip = "urlshortener/identity/ip/v1";

/**
 * @brief Lowercase-hex encodes raw bytes.
 * @param bytes The raw digest bytes.
 * @return The lowercase-hex string (two chars per byte).
 */
std::string toHex(const std::string& bytes)
{
    static const char* const k_hex = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const char c : bytes) {
        const unsigned char byte = static_cast<unsigned char>(c);
        out.push_back(k_hex[byte >> 4]);
        out.push_back(k_hex[byte & 0x0F]);
    }
    return out;
}

}  // namespace

std::string IdentityHasher::hmacRaw(const std::string& key,
                                    const std::string& data)
{
    unsigned int len = 0;
    unsigned char digest[EVP_MAX_MD_SIZE] = {0};
    // An empty HMAC key is legal for OpenSSL's HMAC but never used here (an
    // unusable salt short-circuits before any subkey is derived).
    HMAC(EVP_sha256(),
         key.data(),
         static_cast<int>(key.size()),
         reinterpret_cast<const unsigned char*>(data.data()),
         data.size(),
         digest,
         &len);
    return std::string(reinterpret_cast<const char*>(digest), len);
}

IdentityHasher::IdentityHasher(const std::string& salt)
{
    usable_ = !salt.empty() && salt != k_default_dev_salt;
    if (!usable_) {
        return;
    }
    // Derive the three domain-separated subkeys once.
    visitor_key_ = hmacRaw(salt, k_label_visitor);
    fingerprint_key_ = hmacRaw(salt, k_label_fingerprint);
    ip_key_ = hmacRaw(salt, k_label_ip);
}

bool IdentityHasher::usable() const
{
    return usable_;
}

std::string IdentityHasher::hash(Kind kind, const std::string& value) const
{
    if (!usable_ || value.empty()) {
        return {};
    }
    const std::string* key = nullptr;
    switch (kind) {
        case Kind::visitor:
            key = &visitor_key_;
            break;
        case Kind::fingerprint:
            key = &fingerprint_key_;
            break;
        case Kind::ip:
            key = &ip_key_;
            break;
    }
    return toHex(hmacRaw(*key, value));
}

namespace
{

/**
 * @brief Coarsens a parsed IPv4 address (4 network-order bytes) to its `/24`.
 * @param v4 The four IPv4 octets in network order.
 * @return The `a.b.c.0/24` display string.
 */
std::string coarsenIpv4(const unsigned char v4[4])
{
    char buf[32];
    std::snprintf(buf,
                  sizeof(buf),
                  "%u.%u.%u.0/24",
                  static_cast<unsigned>(v4[0]),
                  static_cast<unsigned>(v4[1]),
                  static_cast<unsigned>(v4[2]));
    return std::string(buf);
}

}  // namespace

std::string IdentityHasher::coarsenIp(const std::string& ip)
{
    if (ip.empty() || ip.size() > 45) {
        return {};
    }

    // Try IPv4 first.
    unsigned char v4[4];
    if (::inet_pton(AF_INET, ip.c_str(), v4) == 1) {
        return coarsenIpv4(v4);
    }

    // Then IPv6 (handles `::ffff:a.b.c.d` IPv4-mapped form too).
    unsigned char v6[16];
    if (::inet_pton(AF_INET6, ip.c_str(), v6) == 1) {
        // IPv4-mapped IPv6 (`::ffff:a.b.c.d`): the first 10 bytes are zero, the
        // next two are 0xff, and the final four are the IPv4 address. Unwrap
        // and coarsen to /24 so a mapped loopback/host is treated exactly like
        // its IPv4 form (ruling 3).
        static const unsigned char k_mapped_prefix[12] = {
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (std::memcmp(v6, k_mapped_prefix, sizeof(k_mapped_prefix)) == 0) {
            return coarsenIpv4(v6 + 12);
        }
        // /48: keep the first 48 bits (three hextets), zero the remaining 80,
        // and render the masked address in CANONICAL RFC 5952 form via
        // address_v6::to_string() (so `::1` -> `::/48`, not `0:0:0::/48`, and a
        // run of zero hextets collapses to a single `::`). The ip hash is taken
        // over this coarse string, so a single canonical, deterministic
        // spelling per /48 is required.
        boost::asio::ip::address_v6::bytes_type masked {};
        for (std::size_t i = 0; i < 6; ++i) {
            masked[i] = v6[i];
        }
        // bytes [6, 16) stay zero (the /48 mask).
        return boost::asio::ip::address_v6(masked).to_string() + "/48";
    }

    return {};
}

}  // namespace analytics
}  // namespace url_shortener
