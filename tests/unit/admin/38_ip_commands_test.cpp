#define BOOST_TEST_MODULE admin_ip_commands
#include <regex>
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/storage/inmemory/in_memory_ip_address_repository.hpp"

// Test type: unit (the ip.* descriptors + their coarse-only, hash-free
//   projection over an in-memory repository).
// Scenario: register ip.list/get/related, run them as an Admin caller and
// assert
//   the coarse `ip_coarse` + surrogate-id output (no `ip_hash`, no full IP, no
//   64-hex, T-168/T-169), the Admin-only gate (read-only -> not_authorized,
//   T-167), and the related shapes (fingerprints/visitors/events).
// Boundaries: not-found id, read-only denial, risk filter.
// On failure first check: identity_commands.cpp ip handlers and
//   registerAdminCommands' ip.* wiring.

using url_shortener::commands::CallerContext;
using url_shortener::commands::CommandErrorCode;
using url_shortener::commands::CommandRegistry;
using url_shortener::commands::CommandRequest;
using url_shortener::commands::CommandResponse;
using url_shortener::storage::InMemoryIpAddressRepository;
using url_shortener::storage::IpRecord;
using url_shortener::storage::RelatedFingerprint;
using url_shortener::storage::RelatedVisitor;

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
    InMemoryIpAddressRepository& repo;
    CommandRegistry registry;

    explicit Registry(InMemoryIpAddressRepository& r)
        : repo(r)
    {
        url_shortener::admin::AdminRuntimeServices services;
        services.ip_addresses = &repo;
        url_shortener::admin::registerAdminCommands(
            registry, services, nullptr);
    }
};

IpRecord sample(const std::string& id,
                long long last_seen,
                const std::string& coarse,
                const std::string& risk)
{
    IpRecord ip;
    ip.id = id;
    ip.ip_coarse = coarse;
    ip.first_seen_at = 1000;
    ip.last_seen_at = last_seen;
    ip.redirect_count = 2;
    ip.current_risk_score = 0;
    ip.current_risk_level = risk;
    // Server-side hash column: must NEVER surface in a view.
    ip.ip_hash = std::string(64, 'c');
    return ip;
}

void assertNoHash(const std::string& body)
{
    BOOST_TEST(body.find("_hash") == std::string::npos);
    static const std::regex sixtyFourHex("[0-9a-f]{64}");
    BOOST_TEST(!std::regex_search(body, sixtyFourHex));
}

}  // namespace

BOOST_AUTO_TEST_CASE(list_is_coarse_and_hash_free)
{
    InMemoryIpAddressRepository repo;
    repo.setIps({sample(k_id_a, 2000, "203.0.113.0/24", "low"),
                 sample(k_id_b, 3000, "2001:db8::/48", "high")});
    Registry reg(repo);

    const CommandResponse res =
        run(reg.registry, admin_caller(), "ip.list", "{}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"total\":2") != std::string::npos);
    BOOST_TEST(res.result_json.find("203.0.113.0/24") != std::string::npos);
    BOOST_TEST(res.result_json.find("2001:db8::/48") != std::string::npos);
    // No full IP ever appears (the stored data is coarse only).
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(list_risk_filter)
{
    InMemoryIpAddressRepository repo;
    repo.setIps({sample(k_id_a, 2000, "203.0.113.0/24", "low"),
                 sample(k_id_b, 3000, "198.51.100.0/24", "high")});
    Registry reg(repo);

    const CommandResponse res = run(
        reg.registry, admin_caller(), "ip.list", "{\"risk_level\":\"high\"}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"total\":1") != std::string::npos);
    BOOST_TEST(res.result_json.find(k_id_b) != std::string::npos);
    BOOST_TEST(res.result_json.find(k_id_a) == std::string::npos);
}

BOOST_AUTO_TEST_CASE(list_read_only_is_refused_not_authorized)
{
    InMemoryIpAddressRepository repo;
    repo.setIps({sample(k_id_a, 2000, "203.0.113.0/24", "low")});
    Registry reg(repo);
    const CommandResponse res =
        run(reg.registry, user_caller(), "ip.list", "{}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::not_authorized));
}

BOOST_AUTO_TEST_CASE(get_returns_coarse_view)
{
    InMemoryIpAddressRepository repo;
    repo.setIps({sample(k_id_a, 2000, "203.0.113.0/24", "low")});
    Registry reg(repo);
    const CommandResponse res = run(reg.registry,
                                    admin_caller(),
                                    "ip.get",
                                    std::string("{\"id\":\"") + k_id_a + "\"}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"ip_coarse\":\"203.0.113.0/24\"")
               != std::string::npos);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(get_unknown_id_is_not_found)
{
    InMemoryIpAddressRepository repo;
    Registry reg(repo);
    const CommandResponse res = run(reg.registry,
                                    admin_caller(),
                                    "ip.get",
                                    std::string("{\"id\":\"") + k_id_a + "\"}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::not_found));
}

BOOST_AUTO_TEST_CASE(related_fingerprints_and_visitors)
{
    InMemoryIpAddressRepository repo;
    repo.setIps({sample(k_id_a, 2000, "203.0.113.0/24", "low")});
    repo.setRelatedFingerprints(
        k_id_a, {RelatedFingerprint {k_id_b, "thumbmark", 0.5, 1500, "low"}});
    repo.setRelatedVisitors(k_id_a,
                            {RelatedVisitor {k_id_b, 1800, 7, "medium"}});
    Registry reg(repo);

    const CommandResponse fps = run(reg.registry,
                                    admin_caller(),
                                    "ip.related",
                                    std::string("{\"id\":\"") + k_id_a
                                        + "\",\"relation\":\"fingerprints\"}");
    BOOST_REQUIRE(fps.ok);
    BOOST_TEST(fps.result_json.find("\"provider\":\"thumbmark\"")
               != std::string::npos);
    assertNoHash(fps.result_json);

    const CommandResponse vis = run(
        reg.registry,
        admin_caller(),
        "ip.related",
        std::string("{\"id\":\"") + k_id_a + "\",\"relation\":\"visitors\"}");
    BOOST_REQUIRE(vis.ok);
    BOOST_TEST(vis.result_json.find("\"redirect_count\":7")
               != std::string::npos);
    BOOST_TEST(vis.result_json.find("\"current_risk_level\":\"medium\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(not_registered_without_repository)
{
    CommandRegistry registry;
    url_shortener::admin::AdminRuntimeServices services;  // ip_addresses null
    url_shortener::admin::registerAdminCommands(registry, services, nullptr);
    const CommandResponse res = run(registry, admin_caller(), "ip.list", "{}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::unknown_command));
}
