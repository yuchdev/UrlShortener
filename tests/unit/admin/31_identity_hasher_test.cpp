#define BOOST_TEST_MODULE admin_identity_hasher
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/analytics/identity_hasher.hpp"
#include "url_shortener/storage/identity_id.hpp"

// Test type: unit (the identity key-derivation + IP coarsening contract and the
//   surrogate-id grammar).
// Scenario: domain separation across the three hash kinds, default/empty-salt
//   refusal (T-177), coarse IPv4 /24 + IPv6 /48 + IPv4-mapped unwrap +
//   loopback/private non-exemption (ruling 3), and the 32-hex surrogate grammar
//   that refuses a 64-hex hash (T-168/T-170).
// Boundaries: empty salt, default dev salt, invalid IP, wrong-length/charset
// id. On failure first check: identity_hasher.cpp and identity_id.cpp.

using url_shortener::analytics::IdentityHasher;
using url_shortener::storage::generateIdentityId;
using url_shortener::storage::isValidIdentityId;

BOOST_AUTO_TEST_CASE(domain_separation_distinct_keys)
{
    IdentityHasher h("a-strong-non-default-identity-salt");
    BOOST_REQUIRE(h.usable());
    const std::string v = h.hash(IdentityHasher::Kind::visitor, "same-value");
    const std::string f =
        h.hash(IdentityHasher::Kind::fingerprint, "same-value");
    const std::string i = h.hash(IdentityHasher::Kind::ip, "same-value");
    // The SAME input under the three kinds yields three different hashes: a
    // fingerprint_hash can never equal an ip_hash or a visitor_id_hash.
    BOOST_TEST(v != f);
    BOOST_TEST(v != i);
    BOOST_TEST(f != i);
    // Full-length hex digest.
    BOOST_TEST(v.size() == 64u);
    // Deterministic.
    BOOST_TEST(v == h.hash(IdentityHasher::Kind::visitor, "same-value"));
}

BOOST_AUTO_TEST_CASE(default_and_empty_salt_refused)
{
    IdentityHasher empty("");
    BOOST_TEST(!empty.usable());
    BOOST_TEST(empty.hash(IdentityHasher::Kind::ip, "203.0.113.0/24").empty());

    IdentityHasher dev("dev-analytics-salt");
    BOOST_TEST(!dev.usable());
    BOOST_TEST(dev.hash(IdentityHasher::Kind::visitor, "x").empty());
}

BOOST_AUTO_TEST_CASE(ipv4_coarsens_to_slash_24)
{
    BOOST_TEST(IdentityHasher::coarsenIp("203.0.113.17") == "203.0.113.0/24");
    // Loopback/private are coarsened by the SAME rule (no exemption).
    BOOST_TEST(IdentityHasher::coarsenIp("127.0.0.1") == "127.0.0.0/24");
    BOOST_TEST(IdentityHasher::coarsenIp("10.1.2.3") == "10.1.2.0/24");
}

BOOST_AUTO_TEST_CASE(ipv6_coarsens_to_slash_48)
{
    // The /48 string is now the CANONICAL RFC 5952 form of the masked address
    // (address_v6::to_string()), not a fixed `%x:%x:%x::` spelling: a run of
    // zero hextets collapses to a single `::`. Changing the spelling now is
    // safe because no identity rows exist yet (the ip hash is taken over this
    // string, so it must be deterministic going forward, which the canonical
    // form is).
    BOOST_TEST(IdentityHasher::coarsenIp("2001:db8:abcd:1234::1")
               == "2001:db8:abcd::/48");
    // A leading-zero /48 collapses canonically to `::/48`, not `0:0:0::/48`.
    BOOST_TEST(IdentityHasher::coarsenIp("::1") == "::/48");
    // An interior single-zero hextet is kept (no over-collapse).
    BOOST_TEST(IdentityHasher::coarsenIp("2001:db8:1::abcd")
               == "2001:db8:1::/48");
}

BOOST_AUTO_TEST_CASE(ipv4_mapped_ipv6_unwraps_to_slash_24)
{
    BOOST_TEST(IdentityHasher::coarsenIp("::ffff:203.0.113.17")
               == "203.0.113.0/24");
}

BOOST_AUTO_TEST_CASE(invalid_ip_yields_empty)
{
    BOOST_TEST(IdentityHasher::coarsenIp("not-an-ip").empty());
    BOOST_TEST(IdentityHasher::coarsenIp("").empty());
    BOOST_TEST(IdentityHasher::coarsenIp("999.999.999.999").empty());
}

BOOST_AUTO_TEST_CASE(surrogate_id_grammar)
{
    BOOST_TEST(isValidIdentityId("0123456789abcdef0123456789abcdef"));
    // A 64-hex hash is NOT a valid id (wrong length) - a hash can never be an
    // `id` input (T-168/T-170).
    BOOST_TEST(!isValidIdentityId(std::string(64, 'a')));
    BOOST_TEST(
        !isValidIdentityId("0123456789ABCDEF0123456789ABCDEF"));  // upper
    BOOST_TEST(!isValidIdentityId("short"));
    BOOST_TEST(!isValidIdentityId(""));
    BOOST_TEST(!isValidIdentityId("0123456789abcdef0123456789abcdeg"));  // 'g'
}

BOOST_AUTO_TEST_CASE(generated_id_is_valid)
{
    const std::string id = generateIdentityId();
    BOOST_REQUIRE(!id.empty());
    BOOST_TEST(isValidIdentityId(id));
    // Two draws differ (astronomically; 128 random bits).
    BOOST_TEST(generateIdentityId() != id);
}
