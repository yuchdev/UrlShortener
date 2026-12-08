#define BOOST_TEST_MODULE admin_visitor_commands
#include <regex>
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/storage/inmemory/in_memory_visitor_profile_repository.hpp"

// Test type: unit (the visitor.* descriptors + their surrogate-id-only,
// hash-free
//   projection over an in-memory repository).
// Scenario: register visitor.list/get/related, run them as an Admin caller and
//   assert the documented shapes, the Admin-only gate (read-only ->
//   not_authorized, T-167), the surrogate-id-only output (no *_hash, no 64-hex,
//   T-168), absent-not-null for an empty primary (T-185), and the related
//   referrer reduction (V-8).
// Boundaries: not-found id, read-only denial, empty primary_fingerprint_id.
// On failure first check: identity_commands.cpp handlers and
//   registerAdminCommands' visitor.* wiring.

using url_shortener::commands::CallerContext;
using url_shortener::commands::CommandErrorCode;
using url_shortener::commands::CommandRegistry;
using url_shortener::commands::CommandRequest;
using url_shortener::commands::CommandResponse;
using url_shortener::storage::InMemoryVisitorProfileRepository;
using url_shortener::storage::RelatedEvent;
using url_shortener::storage::RelatedFingerprint;
using url_shortener::storage::RelatedIp;
using url_shortener::storage::VisitorProfileRecord;

namespace
{

const std::string k_id_a = "0123456789abcdef0123456789abcdef";
const std::string k_id_b = "fedcba9876543210fedcba9876543210";

CallerContext admin_caller()
{
    CallerContext c;
    c.principal = "admin";
    c.control_set = ControlSet::Admin;
    c.transport = "admin";
    return c;
}

CallerContext user_caller()
{
    CallerContext c;
    c.principal = "viewer";
    c.control_set = ControlSet::User;
    c.transport = "admin";
    return c;
}

CommandResponse run(CommandRegistry& registry,
                    const CallerContext& caller,
                    const std::string& command,
                    const std::string& args_json)
{
    CommandRequest req;
    req.v = 1;
    req.id = "r1";
    req.command = command;
    req.args_json = args_json;
    return registry.execute(caller, req);
}

struct Registry
{
    InMemoryVisitorProfileRepository& repo;
    CommandRegistry registry;

    explicit Registry(InMemoryVisitorProfileRepository& r)
        : repo(r)
    {
        url_shortener::admin::AdminRuntimeServices services;
        services.visitor_profiles = &repo;
        url_shortener::admin::registerAdminCommands(
            registry, services, nullptr);
    }
};

VisitorProfileRecord sampleProfile(const std::string& id, long long last_seen)
{
    VisitorProfileRecord v;
    v.id = id;
    v.last_seen_at = last_seen;
    v.first_seen_at = 1000;
    v.redirect_count = 3;
    v.known_fingerprint_count = 2;
    v.known_ip_count = 1;
    v.regeneration_attempt_count = 0;
    v.current_risk_score = 0;
    v.current_risk_level = "low";
    return v;
}

// No console response ever carries a `*_hash` key or a bare 64-hex value
// (T-168).
void assertNoHash(const std::string& body)
{
    BOOST_TEST(body.find("_hash") == std::string::npos);
    static const std::regex sixtyFourHex("[0-9a-f]{64}");
    BOOST_TEST(!std::regex_search(body, sixtyFourHex));
}

}  // namespace

BOOST_AUTO_TEST_CASE(list_returns_surrogate_ids_and_no_hash)
{
    InMemoryVisitorProfileRepository repo;
    repo.setProfiles(
        {sampleProfile(k_id_a, 2000), sampleProfile(k_id_b, 3000)});
    Registry reg(repo);

    const CommandResponse res =
        run(reg.registry, admin_caller(), "visitor.list", "{}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"items\":[") != std::string::npos);
    BOOST_TEST(res.result_json.find("\"total\":2") != std::string::npos);
    BOOST_TEST(res.result_json.find(k_id_a) != std::string::npos);
    // Default sort is last_seen_at desc, so id_b (3000) precedes id_a (2000).
    BOOST_TEST(res.result_json.find(k_id_b) < res.result_json.find(k_id_a));
    // Empty primary_fingerprint_id is ABSENT, not null (T-185).
    BOOST_TEST(res.result_json.find("primary_fingerprint_id")
               == std::string::npos);
    BOOST_TEST(res.result_json.find("\"current_risk_level\":\"low\"")
               != std::string::npos);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(list_read_only_is_refused_not_authorized)
{
    InMemoryVisitorProfileRepository repo;
    repo.setProfiles({sampleProfile(k_id_a, 2000)});
    Registry reg(repo);

    const CommandResponse res =
        run(reg.registry, user_caller(), "visitor.list", "{}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::not_authorized));
}

BOOST_AUTO_TEST_CASE(get_returns_view_plus_related_totals)
{
    InMemoryVisitorProfileRepository repo;
    repo.setProfiles({sampleProfile(k_id_a, 2000)});
    repo.setRelatedFingerprints(
        k_id_a, {RelatedFingerprint {k_id_b, "thumbmark", 0.5, 1500, "low"}});
    repo.setRelatedIps(k_id_a,
                       {RelatedIp {k_id_b, "203.0.113.0/24", 1500, "low"}});
    repo.setRelatedEvents(k_id_a, {});
    Registry reg(repo);

    const CommandResponse res = run(reg.registry,
                                    admin_caller(),
                                    "visitor.get",
                                    std::string("{\"id\":\"") + k_id_a + "\"}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"id\":\"" + k_id_a + "\"")
               != std::string::npos);
    BOOST_TEST(res.result_json.find("\"related\":{") != std::string::npos);
    BOOST_TEST(res.result_json.find("\"fingerprints_total\":1")
               != std::string::npos);
    BOOST_TEST(res.result_json.find("\"ips_total\":1") != std::string::npos);
    BOOST_TEST(res.result_json.find("\"events_total\":0") != std::string::npos);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(get_unknown_id_is_not_found)
{
    InMemoryVisitorProfileRepository repo;
    Registry reg(repo);
    const CommandResponse res = run(reg.registry,
                                    admin_caller(),
                                    "visitor.get",
                                    std::string("{\"id\":\"") + k_id_a + "\"}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::not_found));
}

BOOST_AUTO_TEST_CASE(related_events_referrer_is_origin_only)
{
    InMemoryVisitorProfileRepository repo;
    repo.setProfiles({sampleProfile(k_id_a, 2000)});
    RelatedEvent ev;
    ev.occurred_at = 1500;
    ev.slug = "abc";
    ev.risk_level = "low";
    ev.referrer = "https://user:pw@ref.example.com/secret/path?token=xyz#frag";
    repo.setRelatedEvents(k_id_a, {ev});
    Registry reg(repo);

    const CommandResponse res =
        run(reg.registry,
            admin_caller(),
            "visitor.related",
            std::string("{\"id\":\"") + k_id_a + "\",\"relation\":\"events\"}");
    BOOST_REQUIRE(res.ok);
    // Origin only: no userinfo, no path, no query, no fragment.
    BOOST_TEST(res.result_json.find("https://ref.example.com")
               != std::string::npos);
    BOOST_TEST(res.result_json.find("secret") == std::string::npos);
    BOOST_TEST(res.result_json.find("token=xyz") == std::string::npos);
    BOOST_TEST(res.result_json.find("user:pw") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(related_read_only_is_refused)
{
    InMemoryVisitorProfileRepository repo;
    repo.setProfiles({sampleProfile(k_id_a, 2000)});
    Registry reg(repo);
    const CommandResponse res = run(reg.registry,
                                    user_caller(),
                                    "visitor.related",
                                    std::string("{\"id\":\"") + k_id_a
                                        + "\",\"relation\":\"fingerprints\"}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::not_authorized));
}

BOOST_AUTO_TEST_CASE(not_registered_without_repository)
{
    // Public/non-admin runtimes pass no visitor repo, so visitor.* are absent.
    CommandRegistry registry;
    url_shortener::admin::AdminRuntimeServices
        services;  // visitor_profiles null
    url_shortener::admin::registerAdminCommands(registry, services, nullptr);
    const CommandResponse res =
        run(registry, admin_caller(), "visitor.list", "{}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::unknown_command));
}
