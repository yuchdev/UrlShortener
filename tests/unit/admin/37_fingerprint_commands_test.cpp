#define BOOST_TEST_MODULE admin_fingerprint_commands
#include <regex>
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/commands/error_codes.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp"

// Test type: unit (the fingerprint.* descriptors + their coarse/surrogate-only,
//   hash-free projection over an in-memory repository).
// Scenario: register fingerprint.list/get/related, run them as an Admin caller
//   and assert the documented shapes, the Admin-only gate (read-only ->
//   not_authorized, T-167), surrogate-id-only output (no *_hash, no 64-hex, no
//   raw component, T-168), absent-not-null `signals` (T-185), and the related
//   shapes (ips/events/regenerations).
// Boundaries: not-found id, read-only denial, empty signals, provider/risk
//   filters.
// On failure first check: identity_commands.cpp fingerprint handlers and
//   registerAdminCommands' fingerprint.* wiring.

using url_shortener::commands::CallerContext;
using url_shortener::commands::CommandErrorCode;
using url_shortener::commands::CommandRegistry;
using url_shortener::commands::CommandRequest;
using url_shortener::commands::CommandResponse;
using url_shortener::storage::FingerprintRecord;
using url_shortener::storage::FingerprintSignal;
using url_shortener::storage::InMemoryFingerprintRepository;
using url_shortener::storage::RelatedEvent;
using url_shortener::storage::RelatedIp;
using url_shortener::storage::RelatedRegeneration;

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
    InMemoryFingerprintRepository& repo;
    CommandRegistry registry;

    explicit Registry(InMemoryFingerprintRepository& r)
        : repo(r)
    {
        url_shortener::admin::AdminRuntimeServices services;
        services.fingerprints = &repo;
        url_shortener::admin::registerAdminCommands(
            registry, services, nullptr);
    }
};

FingerprintRecord sample(const std::string& id,
                         long long last_seen,
                         const std::string& provider)
{
    FingerprintRecord f;
    f.id = id;
    f.visitor_profile_id = k_id_b;
    f.provider = provider;
    f.confidence = 0.87;
    f.first_seen_at = 1000;
    f.last_seen_at = last_seen;
    f.redirect_count = 4;
    f.current_risk_score = 0;
    f.current_risk_level = "low";
    // Server-side hash columns: must NEVER surface in a view.
    f.fingerprint_hash = std::string(64, 'a');
    f.visitor_id_hash = std::string(64, 'b');
    return f;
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
    InMemoryFingerprintRepository repo;
    repo.setFingerprints(
        {sample(k_id_a, 2000, "thumbmark"), sample(k_id_b, 3000, "noop")});
    Registry reg(repo);

    const CommandResponse res =
        run(reg.registry, admin_caller(), "fingerprint.list", "{}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"total\":2") != std::string::npos);
    BOOST_TEST(res.result_json.find("\"provider\":\"thumbmark\"")
               != std::string::npos);
    // Default sort last_seen_at desc: id_b (3000) precedes id_a (2000).
    BOOST_TEST(res.result_json.find(k_id_b) < res.result_json.find(k_id_a));
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(list_provider_filter)
{
    InMemoryFingerprintRepository repo;
    repo.setFingerprints(
        {sample(k_id_a, 2000, "thumbmark"), sample(k_id_b, 3000, "noop")});
    Registry reg(repo);

    const CommandResponse res = run(reg.registry,
                                    admin_caller(),
                                    "fingerprint.list",
                                    "{\"provider\":\"noop\"}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"total\":1") != std::string::npos);
    BOOST_TEST(res.result_json.find(k_id_b) != std::string::npos);
    BOOST_TEST(res.result_json.find(k_id_a) == std::string::npos);
}

BOOST_AUTO_TEST_CASE(list_read_only_is_refused_not_authorized)
{
    InMemoryFingerprintRepository repo;
    repo.setFingerprints({sample(k_id_a, 2000, "thumbmark")});
    Registry reg(repo);
    const CommandResponse res =
        run(reg.registry, user_caller(), "fingerprint.list", "{}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::not_authorized));
}

BOOST_AUTO_TEST_CASE(get_with_signals_and_risk_reasons)
{
    InMemoryFingerprintRepository repo;
    repo.setFingerprints({sample(k_id_a, 2000, "thumbmark")});
    repo.setSignals(k_id_a,
                    {FingerprintSignal {"browser_family", "chrome"},
                     FingerprintSignal {"bot", "false"}});
    Registry reg(repo);

    const CommandResponse res = run(reg.registry,
                                    admin_caller(),
                                    "fingerprint.get",
                                    std::string("{\"id\":\"") + k_id_a + "\"}");
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"id\":\"" + k_id_a + "\"")
               != std::string::npos);
    BOOST_TEST(res.result_json.find("\"signals\":[") != std::string::npos);
    BOOST_TEST(res.result_json.find("browser_family") != std::string::npos);
    BOOST_TEST(res.result_json.find("\"risk_reasons\":[]")
               != std::string::npos);
    assertNoHash(res.result_json);
}

BOOST_AUTO_TEST_CASE(get_without_signals_omits_signals_key)
{
    InMemoryFingerprintRepository repo;
    repo.setFingerprints({sample(k_id_a, 2000, "thumbmark")});
    Registry reg(repo);

    const CommandResponse res = run(reg.registry,
                                    admin_caller(),
                                    "fingerprint.get",
                                    std::string("{\"id\":\"") + k_id_a + "\"}");
    BOOST_REQUIRE(res.ok);
    // signals ABSENT when none recorded (never null, T-185); risk_reasons still
    // [].
    BOOST_TEST(res.result_json.find("\"signals\"") == std::string::npos);
    BOOST_TEST(res.result_json.find("\"risk_reasons\":[]")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(get_unknown_id_is_not_found)
{
    InMemoryFingerprintRepository repo;
    Registry reg(repo);
    const CommandResponse res = run(reg.registry,
                                    admin_caller(),
                                    "fingerprint.get",
                                    std::string("{\"id\":\"") + k_id_a + "\"}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::not_found));
}

BOOST_AUTO_TEST_CASE(related_ips_and_regenerations_and_events)
{
    InMemoryFingerprintRepository repo;
    repo.setFingerprints({sample(k_id_a, 2000, "thumbmark")});
    repo.setRelatedIps(k_id_a,
                       {RelatedIp {k_id_b, "203.0.113.0/24", 1500, "low"}});
    RelatedRegeneration rg;
    rg.occurred_at = 1600;
    repo.setRelatedRegenerations(k_id_a, {rg});
    RelatedEvent ev;
    ev.occurred_at = 1700;
    ev.slug = "abc";
    ev.referrer = "https://user:pw@ref.example.com/secret?token=xyz";
    repo.setRelatedEvents(k_id_a, {ev});
    Registry reg(repo);

    const CommandResponse ips =
        run(reg.registry,
            admin_caller(),
            "fingerprint.related",
            std::string("{\"id\":\"") + k_id_a + "\",\"relation\":\"ips\"}");
    BOOST_REQUIRE(ips.ok);
    BOOST_TEST(ips.result_json.find("203.0.113.0/24") != std::string::npos);
    assertNoHash(ips.result_json);

    const CommandResponse regens =
        run(reg.registry,
            admin_caller(),
            "fingerprint.related",
            std::string("{\"id\":\"") + k_id_a
                + "\",\"relation\":\"regenerations\"}");
    BOOST_REQUIRE(regens.ok);
    BOOST_TEST(regens.result_json.find("\"occurred_at\":1600")
               != std::string::npos);

    const CommandResponse events =
        run(reg.registry,
            admin_caller(),
            "fingerprint.related",
            std::string("{\"id\":\"") + k_id_a + "\",\"relation\":\"events\"}");
    BOOST_REQUIRE(events.ok);
    // Referrer reduced to origin only (V-8).
    BOOST_TEST(events.result_json.find("https://ref.example.com")
               != std::string::npos);
    BOOST_TEST(events.result_json.find("secret") == std::string::npos);
    BOOST_TEST(events.result_json.find("token=xyz") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(not_registered_without_repository)
{
    CommandRegistry registry;
    url_shortener::admin::AdminRuntimeServices services;  // fingerprints null
    url_shortener::admin::registerAdminCommands(registry, services, nullptr);
    const CommandResponse res =
        run(registry, admin_caller(), "fingerprint.list", "{}");
    BOOST_TEST(!res.ok);
    BOOST_TEST((res.error.code == CommandErrorCode::unknown_command));
}
