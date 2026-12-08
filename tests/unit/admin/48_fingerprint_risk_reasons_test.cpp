#define BOOST_TEST_MODULE admin_fingerprint_risk_reasons
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/security/control_set.hpp"
#include "url_shortener/storage/inmemory/in_memory_fingerprint_repository.hpp"

// Test type: unit (the `fingerprint.get` reason projection — Task 06.0 defect
// 1). Scenario: a fingerprint stored with risk-reason codes returns them
// verbatim in
//   `risk_reasons[]` (the handler previously wrote a literal empty array); a
//   fingerprint with no reasons still returns the key as an empty array
//   (T-185); the codes ride the record from the repository, never a hash.
// Boundaries: a scored fingerprint (non-empty reasons), an unscored one
// (empty),
//   reason order preserved as stored.
// On failure first check: handle_fp_get in identity_commands.cpp and the
//   current_risk_reasons read in the fingerprint repositories.

using url_shortener::commands::CallerContext;
using url_shortener::commands::CommandRegistry;
using url_shortener::commands::CommandRequest;
using url_shortener::commands::CommandResponse;
using url_shortener::storage::FingerprintRecord;
using url_shortener::storage::InMemoryFingerprintRepository;

namespace
{

const std::string k_id = "0123456789abcdef0123456789abcdef";
const std::string k_visitor = "fedcba9876543210fedcba9876543210";

CallerContext admin_caller()
{
    CallerContext c;
    c.principal = "admin";
    c.control_set = ControlSet::Admin;
    c.transport = "admin";
    return c;
}

CommandResponse get(CommandRegistry& registry, const std::string& id)
{
    CommandRequest req;
    req.v = 1;
    req.id = "r1";
    req.command = "fingerprint.get";
    req.args_json = std::string("{\"id\":\"") + id + "\"}";
    return registry.execute(admin_caller(), req);
}

FingerprintRecord scored(std::vector<std::string> reasons)
{
    FingerprintRecord f;
    f.id = k_id;
    f.visitor_profile_id = k_visitor;
    f.provider = "thumbmark";
    f.confidence = 0.5;
    f.first_seen_at = 1000;
    f.last_seen_at = 2000;
    f.redirect_count = 8;
    f.current_risk_score = 90;
    f.current_risk_level = "critical";
    f.risk_reasons = std::move(reasons);
    return f;
}

// CommandRegistry is non-copyable/non-movable, so it is built in place and
// held.
struct Registry
{
    CommandRegistry registry;

    explicit Registry(InMemoryFingerprintRepository& repo)
    {
        url_shortener::admin::AdminRuntimeServices services;
        services.fingerprints = &repo;
        url_shortener::admin::registerAdminCommands(
            registry, services, nullptr);
    }
};

}  // namespace

// Scenario: a scored fingerprint returns its stored reason codes, in order.
BOOST_AUTO_TEST_CASE(scored_fingerprint_returns_its_reasons)
{
    InMemoryFingerprintRepository repo;
    repo.setFingerprints({scored({"bad_bot_detected",
                                  "many_fingerprints_from_same_ip",
                                  "fingerprint_regeneration_burst"})});
    Registry reg(repo);

    const CommandResponse res = get(reg.registry, k_id);
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"risk_reasons\":[\"bad_bot_detected\","
                                    "\"many_fingerprints_from_same_ip\","
                                    "\"fingerprint_regeneration_burst\"]")
               != std::string::npos);
    // The reasons ride the record; no hash column ever surfaces.
    BOOST_TEST(res.result_json.find("_hash") == std::string::npos);
}

// Boundary: an unscored fingerprint still returns the key as an empty array.
BOOST_AUTO_TEST_CASE(unscored_fingerprint_returns_empty_array)
{
    InMemoryFingerprintRepository repo;
    repo.setFingerprints({scored({})});
    Registry reg(repo);

    const CommandResponse res = get(reg.registry, k_id);
    BOOST_REQUIRE(res.ok);
    BOOST_TEST(res.result_json.find("\"risk_reasons\":[]")
               != std::string::npos);
}
