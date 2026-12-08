#define BOOST_TEST_MODULE admin_masking_service
#include <regex>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>

#include "../app/app_test_fakes.hpp"
#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/admin/service/admin_analytics_service.hpp"
#include "url_shortener/admin/service/masking_service.hpp"
#include "url_shortener/admin/service/privacy_policy.hpp"
#include "url_shortener/analytics/click_event.hpp"
#include "url_shortener/app/link_command_service.hpp"
#include "url_shortener/app/link_lister.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/storage/i_fingerprint_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_analytics_repository.hpp"
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

// Test type: unit (characterization + MaskingService/PrivacyPolicy behaviour).
// Scenario: pin the exact JSON of every admin surface the Task 08.0 masking
//   rewire touches (visitor/fingerprint/ip list/get/related, analytics
//   link_events, analytics link_visitors) from fixed fixtures, proving the
//   rewire through admin::MaskingService is byte-identical (T-221); and assert
//   the uniform coarse/masked-IP + surrogate + hash-only matrix directly on
//   MaskingService (maskIp identity, raw-component strip, every IdentityField
//   suppressed, the clickEventColumns allowlist with no *_hash, T-220/T-222).
// Boundaries: absent-not-null (empty optional ids / empty signals), hostile
//   referrer origin reduction, raw-component strip over normalized signals.
// On failure first check: MaskingService/appendMaskedClickEventJson
//   (masking_service.cpp), the identity handlers (identity_commands.cpp), and
//   AdminAnalyticsService::linkEvents (admin_analytics_service.cpp).

using namespace url_shortener;
using url_shortener::admin::IdentityField;
using url_shortener::admin::MaskingService;
using url_shortener::admin::PrivacyPolicy;
using url_shortener::commands::CallerContext;
using url_shortener::commands::CommandRegistry;
using url_shortener::commands::CommandRequest;
using url_shortener::commands::CommandResponse;

namespace
{

const std::string k_vid = "0123456789abcdef0123456789abcdef";
const std::string k_fid = "fedcba9876543210fedcba9876543210";
const std::string k_iid = "aaaabbbbccccddddeeeeffff00001111";
const std::string k_ref = "11112222333344445555666677778888";

CallerContext admin_caller()
{
    CallerContext c;
    c.principal = "admin";
    c.control_set = ControlSet::Admin;
    c.transport = "admin";
    return c;
}

CommandResponse run(CommandRegistry& registry,
                    const std::string& command,
                    const std::string& args_json)
{
    CommandRequest req;
    req.v = 1;
    req.id = "r1";
    req.command = command;
    req.args_json = args_json;
    return registry.execute(admin_caller(), req);
}

// Wires all three identity repositories into @p registry so every identity
// command can be exercised through the real registration path. The registry is
// non-copyable/non-movable, so it is populated in place.
void wireIdentity(CommandRegistry& registry,
                  storage::InMemoryVisitorProfileRepository& visitors,
                  storage::InMemoryFingerprintRepository& fingerprints,
                  storage::InMemoryIpAddressRepository& ips)
{
    admin::AdminRuntimeServices services;
    services.visitor_profiles = &visitors;
    services.fingerprints = &fingerprints;
    services.ip_addresses = &ips;
    admin::registerAdminCommands(registry, services, nullptr);
}

storage::VisitorProfileRecord sampleVisitor()
{
    storage::VisitorProfileRecord v;
    v.id = k_vid;
    v.primary_fingerprint_id = "";  // empty -> omitted (absent, not null)
    v.first_seen_at = 1000;
    v.last_seen_at = 2000;
    v.redirect_count = 3;
    v.known_fingerprint_count = 2;
    v.known_ip_count = 1;
    v.regeneration_attempt_count = 0;
    v.current_risk_score = 0;
    v.current_risk_level = "low";
    return v;
}

storage::FingerprintRecord sampleFingerprint()
{
    storage::FingerprintRecord f;
    f.id = k_fid;
    f.visitor_profile_id = k_vid;
    f.provider = "thumbmark";
    f.confidence = 0.87;
    f.first_seen_at = 1000;
    f.last_seen_at = 2000;
    f.redirect_count = 4;
    f.current_risk_score = 0;
    f.current_risk_level = "low";
    // Server-side HMAC join keys: MUST NEVER surface in a view.
    f.fingerprint_hash = std::string(64, 'a');
    f.visitor_id_hash = std::string(64, 'b');
    return f;
}

storage::IpRecord sampleIp()
{
    storage::IpRecord ip;
    ip.id = k_iid;
    ip.ip_coarse = "203.0.113.0/24";
    ip.first_seen_at = 1000;
    ip.last_seen_at = 2000;
    ip.redirect_count = 5;
    ip.current_risk_score = 0;
    ip.current_risk_level = "low";
    ip.ip_hash = std::string(64, 'c');  // MUST NEVER surface
    return ip;
}

storage::RelatedEvent sampleRelatedEvent()
{
    storage::RelatedEvent e;
    e.occurred_at = 1500;
    e.slug = "abc";
    e.risk_level = "low";
    e.referrer = "https://user:pw@ref.example.com/secret?token=xyz#frag";
    return e;
}

std::chrono::system_clock::time_point tp(long long epoch)
{
    return std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
}

// No admin response ever carries a `*_hash` key or a bare 64-hex value.
void assertNoHash(const std::string& body)
{
    BOOST_TEST(body.find("_hash") == std::string::npos);
    static const std::regex sixtyFourHex("[0-9a-f]{64}");
    BOOST_TEST(!std::regex_search(body, sixtyFourHex));
}

}  // namespace

// ---------------------------------------------------------------------------
// Characterization: identity command surfaces (byte-identical, T-221).
// ---------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(visitor_list_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    visitors.setProfiles({sampleVisitor()});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res = run(reg, "visitor.list", "{}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"items\":[{\"id\":\"" + k_vid +
        "\",\"first_seen_at\":1000,\"last_seen_at\":2000,\"redirect_count\":3,"
        "\"known_fingerprint_count\":2,\"known_ip_count\":1,"
        "\"regeneration_attempt_count\":0,\"current_risk_score\":0,"
        "\"current_risk_level\":\"low\"}],\"offset\":0,\"limit\":50,"
        "\"total\":1}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(visitor_get_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    visitors.setProfiles({sampleVisitor()});
    visitors.setRelatedFingerprints(
        k_vid,
        {storage::RelatedFingerprint {k_fid, "thumbmark", 0.5, 1500, "low"}});
    visitors.setRelatedIps(
        k_vid, {storage::RelatedIp {k_iid, "203.0.113.0/24", 1500, "low"}});
    visitors.setRelatedEvents(k_vid, {});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res =
        run(reg, "visitor.get", "{\"id\":\"" + k_vid + "\"}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"id\":\"" + k_vid +
        "\",\"first_seen_at\":1000,\"last_seen_at\":2000,\"redirect_count\":3,"
        "\"known_fingerprint_count\":2,\"known_ip_count\":1,"
        "\"regeneration_attempt_count\":0,\"current_risk_score\":0,"
        "\"current_risk_level\":\"low\",\"related\":{\"fingerprints_total\":1,"
        "\"ips_total\":1,\"events_total\":0}}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(visitor_related_events_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    visitors.setProfiles({sampleVisitor()});
    visitors.setRelatedEvents(k_vid, {sampleRelatedEvent()});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res =
        run(reg,
            "visitor.related",
            "{\"id\":\"" + k_vid + "\",\"relation\":\"events\"}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"items\":[{\"occurred_at\":1500,\"slug\":\"abc\","
        "\"risk_level\":\"low\",\"referrer\":\"https://ref.example.com\"}],"
        "\"offset\":0,\"limit\":50,\"total\":1}";
    BOOST_TEST(res.result_json == expected);
}

BOOST_AUTO_TEST_CASE(visitor_related_ips_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    visitors.setProfiles({sampleVisitor()});
    visitors.setRelatedIps(
        k_vid, {storage::RelatedIp {k_iid, "203.0.113.0/24", 1500, "low"}});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res =
        run(reg,
            "visitor.related",
            "{\"id\":\"" + k_vid + "\",\"relation\":\"ips\"}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"items\":[{\"id\":\"" + k_iid +
        "\",\"ip_coarse\":\"203.0.113.0/24\",\"last_seen_at\":1500,"
        "\"current_risk_level\":\"low\"}],\"offset\":0,\"limit\":50,"
        "\"total\":1}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(fingerprint_list_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    fingerprints.setFingerprints({sampleFingerprint()});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res = run(reg, "fingerprint.list", "{}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"items\":[{\"id\":\"" + k_fid + "\",\"visitor_profile_id\":\"" +
        k_vid +
        "\",\"provider\":\"thumbmark\",\"confidence\":0.87,"
        "\"first_seen_at\":1000,\"last_seen_at\":2000,\"redirect_count\":4,"
        "\"current_risk_score\":0,\"current_risk_level\":\"low\"}],"
        "\"offset\":0,\"limit\":50,\"total\":1}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(fingerprint_get_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    fingerprints.setFingerprints({sampleFingerprint()});
    fingerprints.setSignals(
        k_fid,
        {storage::FingerprintSignal {"browser_family", "chrome"},
         storage::FingerprintSignal {"bot", "false"}});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res =
        run(reg, "fingerprint.get", "{\"id\":\"" + k_fid + "\"}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"id\":\"" + k_fid + "\",\"visitor_profile_id\":\"" + k_vid +
        "\",\"provider\":\"thumbmark\",\"confidence\":0.87,"
        "\"first_seen_at\":1000,\"last_seen_at\":2000,\"redirect_count\":4,"
        "\"current_risk_score\":0,\"current_risk_level\":\"low\","
        "\"signals\":[{\"name\":\"bot\",\"value\":\"false\"},"
        "{\"name\":\"browser_family\",\"value\":\"chrome\"}],"
        "\"risk_reasons\":[]}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(fingerprint_related_ips_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    fingerprints.setFingerprints({sampleFingerprint()});
    fingerprints.setRelatedIps(
        k_fid, {storage::RelatedIp {k_iid, "203.0.113.0/24", 1500, "low"}});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res =
        run(reg,
            "fingerprint.related",
            "{\"id\":\"" + k_fid + "\",\"relation\":\"ips\"}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"items\":[{\"id\":\"" + k_iid +
        "\",\"ip_coarse\":\"203.0.113.0/24\",\"last_seen_at\":1500,"
        "\"current_risk_level\":\"low\"}],\"offset\":0,\"limit\":50,"
        "\"total\":1}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(ip_list_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    ips.setIps({sampleIp()});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res = run(reg, "ip.list", "{}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"items\":[{\"id\":\"" + k_iid +
        "\",\"ip_coarse\":\"203.0.113.0/24\",\"first_seen_at\":1000,"
        "\"last_seen_at\":2000,\"redirect_count\":5,\"current_risk_score\":0,"
        "\"current_risk_level\":\"low\"}],\"offset\":0,\"limit\":50,"
        "\"total\":1}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(ip_get_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    ips.setIps({sampleIp()});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res =
        run(reg, "ip.get", "{\"id\":\"" + k_iid + "\"}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"id\":\"" + k_iid +
        "\",\"ip_coarse\":\"203.0.113.0/24\",\"first_seen_at\":1000,"
        "\"last_seen_at\":2000,\"redirect_count\":5,\"current_risk_score\":0,"
        "\"current_risk_level\":\"low\"}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(ip_related_fingerprints_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    ips.setIps({sampleIp()});
    ips.setRelatedFingerprints(
        k_iid,
        {storage::RelatedFingerprint {k_fid, "thumbmark", 0.5, 1500, "low"}});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res =
        run(reg,
            "ip.related",
            "{\"id\":\"" + k_iid + "\",\"relation\":\"fingerprints\"}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"items\":[{\"id\":\"" + k_fid +
        "\",\"provider\":\"thumbmark\",\"confidence\":0.5,"
        "\"last_seen_at\":1500,\"current_risk_level\":\"low\"}],"
        "\"offset\":0,\"limit\":50,\"total\":1}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(ip_related_visitors_is_byte_identical)
{
    storage::InMemoryVisitorProfileRepository visitors;
    storage::InMemoryFingerprintRepository fingerprints;
    storage::InMemoryIpAddressRepository ips;
    ips.setIps({sampleIp()});
    ips.setRelatedVisitors(k_iid,
                           {storage::RelatedVisitor {k_vid, 1500, 2, "low"}});
    CommandRegistry reg;
    wireIdentity(reg, visitors, fingerprints, ips);

    const CommandResponse res =
        run(reg,
            "ip.related",
            "{\"id\":\"" + k_iid + "\",\"relation\":\"visitors\"}");
    BOOST_REQUIRE(res.ok);
    const std::string expected =
        "{\"items\":[{\"id\":\"" + k_vid +
        "\",\"last_seen_at\":1500,\"redirect_count\":2,"
        "\"current_risk_level\":\"low\"}],\"offset\":0,\"limit\":50,"
        "\"total\":1}";
    BOOST_TEST(res.result_json == expected);
    assertNoHash(res.result_json);
}

// ---------------------------------------------------------------------------
// Characterization: analytics.link_events + link_visitors (byte-identical).
// ---------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(link_events_projection_is_byte_identical)
{
    storage::memory::InMemoryClickEventRepository clicks;
    analytics::ClickEvent e;
    e.event_id = "e1";
    e.occurred_at = tp(100);
    e.slug = "ab";
    e.link_id = "lid-ab";
    e.domain = "a.test";
    e.status_code = 301;
    e.referrer = "https://ref.test/";
    e.user_agent = "Mozilla";
    e.client_id_hash = "CLIENT_HASH_MUST_NOT_LEAK";
    clicks.InsertBatch({e});

    struct Lister final : public app::ILinkLister
    {
        app::Result<app::LinkListPage> list(
            const app::LinkListQuery&) const override
        {
            app::Result<app::LinkListPage> out;
            out.value = app::LinkListPage {};
            return out;
        }
    } lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    test_fakes::FakeLinkStore store;
    Link link;
    link.id = "id-ab";
    link.slug = "ab";
    link.target_url = "https://example.test/ab";
    link.created_at = "2026-01-01T00:00:00Z";
    link.updated_at = "2026-01-02T00:00:00Z";
    link.enabled = true;
    store.seed(link);
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {
        clicks, lister, identity, clock, &link_service};
    admin::AdminLinkEventsQuery q;
    q.slug = "ab";
    q.from = 0;
    q.to = 100000;
    q.offset = 0;
    q.limit = 50;
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkEvents(q, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    const std::string expected =
        "{\"items\":[{\"event_id\":\"e1\",\"occurred_at\":100,"
        "\"status_code\":301,\"domain\":\"a.test\","
        "\"referrer\":\"https://ref.test\",\"user_agent\":\"Mozilla\"}],"
        "\"offset\":0,\"limit\":50,\"total\":1}";
    BOOST_TEST(json == expected);
    BOOST_TEST(json.find("client_id_hash") == std::string::npos);
    assertNoHash(json);
}

BOOST_AUTO_TEST_CASE(link_visitors_projection_is_byte_identical)
{
    storage::memory::InMemoryClickEventRepository clicks;
    struct Lister final : public app::ILinkLister
    {
        app::Result<app::LinkListPage> list(
            const app::LinkListQuery&) const override
        {
            app::Result<app::LinkListPage> out;
            out.value = app::LinkListPage {};
            return out;
        }
    } lister;
    storage::InMemoryAdminAnalyticsRepository identity;
    storage::VisitorSummary row;
    row.visitor_id = k_vid;
    row.first_seen_at = 1000;
    row.last_seen_at = 2000;
    row.redirect_count = 3;
    row.risk_level = "low";
    identity.setVisitors({row});
    test_fakes::FakeLinkStore store;
    Link link;
    link.id = "id-ab";
    link.slug = "ab";
    link.target_url = "https://example.test/ab";
    link.created_at = "2026-01-01T00:00:00Z";
    link.updated_at = "2026-01-02T00:00:00Z";
    link.enabled = true;
    store.seed(link);
    test_fakes::FakeLinkStatsReader reader;
    ServerConfig cfg = test_fakes::makeTestConfig();
    app::LinkCommandService link_service {store, reader, cfg};
    ManualClock clock {tp(1'000'000)};

    admin::AdminAnalyticsService svc {
        clicks, lister, identity, clock, &link_service};
    std::string json;
    std::string err;
    BOOST_REQUIRE(svc.linkVisitors("ab", 0, 50, &json, &err)
                  == admin::AdminLinkReadStatus::ok);
    const std::string expected =
        "{\"items\":[{\"visitor_id\":\"" + k_vid +
        "\",\"first_seen_at\":1000,\"last_seen_at\":2000,\"redirect_count\":3,"
        "\"risk_level\":\"low\"}],\"offset\":0,\"limit\":50,\"total\":1,"
        "\"tracking\":{\"available\":false}}";
    BOOST_TEST(json == expected);
    assertNoHash(json);
}

// ---------------------------------------------------------------------------
// MaskingService: the uniform matrix directly (T-220/T-222, ADR 0004 §11).
// ---------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(mask_ip_is_the_identity_over_a_coarse_value)
{
    const MaskingService masking {PrivacyPolicy {PrivacyPolicy::Config {}}};
    BOOST_TEST(masking.maskIp("203.0.113.0/24") == "203.0.113.0/24");
    BOOST_TEST(masking.maskIp("2001:db8::/48") == "2001:db8::/48");
    BOOST_TEST(masking.maskIp("") == "");
}

BOOST_AUTO_TEST_CASE(strip_raw_fingerprint_components_removes_only_raw_names)
{
    const MaskingService masking {PrivacyPolicy {PrivacyPolicy::Config {}}};
    admin::FingerprintSignals signals = {
        storage::FingerprintSignal {"canvas", "RAW"},
        storage::FingerprintSignal {"browser_family", "chrome"},
        storage::FingerprintSignal {"webgl", "RAW"},
        storage::FingerprintSignal {"bot", "false"},
        storage::FingerprintSignal {"audio", "RAW"},
        storage::FingerprintSignal {"font", "RAW"},
    };
    masking.stripRawFingerprintComponents(signals);
    BOOST_REQUIRE_EQUAL(signals.size(), 2u);
    BOOST_TEST(signals[0].name == "browser_family");
    BOOST_TEST(signals[1].name == "bot");
}

BOOST_AUTO_TEST_CASE(every_identity_field_is_suppressed)
{
    const MaskingService masking {PrivacyPolicy {PrivacyPolicy::Config {}}};
    BOOST_TEST(masking.isSuppressed(IdentityField::visitor_id_hash));
    BOOST_TEST(masking.isSuppressed(IdentityField::fingerprint_hash));
    BOOST_TEST(masking.isSuppressed(IdentityField::ip_hash));
    BOOST_TEST(masking.isSuppressed(IdentityField::client_id_hash));
}

BOOST_AUTO_TEST_CASE(click_event_columns_are_the_hash_free_allowlist)
{
    const MaskingService masking {PrivacyPolicy {PrivacyPolicy::Config {}}};
    const std::vector<std::string> expected = {"event_id",
                                               "occurred_at",
                                               "status_code",
                                               "domain",
                                               "referrer",
                                               "user_agent"};
    BOOST_REQUIRE_EQUAL(masking.clickEventColumns().size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        BOOST_TEST(masking.clickEventColumns()[i] == expected[i]);
    }
    for (const std::string& column : masking.clickEventColumns()) {
        BOOST_TEST(column.find("hash") == std::string::npos);
    }
}

BOOST_AUTO_TEST_CASE(append_masked_click_event_json_matches_live_and_omits_hash)
{
    const MaskingService masking {PrivacyPolicy {PrivacyPolicy::Config {}}};
    analytics::ClickEvent e;
    e.event_id = "e1";
    e.occurred_at = tp(100);
    e.slug = "ab";
    e.domain = "a.test";
    e.status_code = 301;
    e.referrer = "https://user:pw@ref.test/p?x=1#f";
    e.user_agent = "Mozilla";
    e.client_id_hash = "CLIENT_HASH_MUST_NOT_LEAK";

    std::string out;
    admin::appendMaskedClickEventJson(&out, masking, e, 1024, nullptr);
    const std::string expected =
        "{\"event_id\":\"e1\",\"occurred_at\":100,\"status_code\":301,"
        "\"domain\":\"a.test\",\"referrer\":\"https://ref.test\","
        "\"user_agent\":\"Mozilla\"}";
    BOOST_TEST(out == expected);
    BOOST_TEST(out.find("client_id_hash") == std::string::npos);
    BOOST_TEST(out.find("CLIENT_HASH") == std::string::npos);

    // A slug label is appended only for the slug-less export (subtask 02).
    std::string labelled;
    const std::string slug = "ab";
    admin::appendMaskedClickEventJson(&labelled, masking, e, 1024, &slug);
    BOOST_TEST(labelled.find("\"slug\":\"ab\"}") != std::string::npos);
    BOOST_TEST(labelled.find("client_id_hash") == std::string::npos);
}
