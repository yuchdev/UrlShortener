#define BOOST_TEST_MODULE admin_export_transport_isolation_test
#include <string>

#include <boost/test/unit_test.hpp>

#include "export_test_support.hpp"

// Test type: integration (export commands are admin-runtime-only, T-227/G8).
// Scenario: export.analytics/export.events resolve to unknown_command in a
//   public command runtime (the one cmd/serve-stdio/tui/public-REST share),
//   while they ARE registered in the admin runtime.
// Boundaries: public runtime (no admin bundle) vs admin runtime.
// On failure first check: registerAdminCommands export gating (export_deps
//   nullptr in public runtimes), command_runtime.cpp admin block.

using namespace exporttest;

namespace
{

commands::CommandResponse runCommand(composition::CommandRuntime& runtime,
                                     const std::string& command,
                                     const std::string& args_json)
{
    commands::CommandRequest req;
    req.v = 1;
    req.id = "t87";
    req.command = command;
    req.args_json = args_json;
    return runtime.registry->execute(ExportHarness::caller(ControlSet::Admin),
                                     req);
}

}  // namespace

BOOST_AUTO_TEST_CASE(export_commands_absent_from_public_runtime)
{
    ServerConfig config;
    app::LinkBackendHandle backend;
    composition::CommandRuntimeOptions opts;  // no admin bundle
    composition::CommandRuntime runtime =
        composition::build_command_runtime(config, backend, opts);

    const auto analytics = runCommand(runtime, "export.analytics", "{}");
    BOOST_TEST(!analytics.ok);
    BOOST_TEST(
        (analytics.error.code == commands::CommandErrorCode::unknown_command));

    const auto events = runCommand(runtime, "export.events", "{}");
    BOOST_TEST(!events.ok);
    BOOST_TEST(
        (events.error.code == commands::CommandErrorCode::unknown_command));
}

BOOST_AUTO_TEST_CASE(export_commands_present_in_admin_runtime)
{
    ExportHarness h;
    const auto analytics = runCommand(
        *h.runtime,
        "export.analytics",
        "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}");
    // Registered: it is accepted as a job (or at worst a validation error), but
    // never unknown_command.
    BOOST_TEST(
        (analytics.error.code != commands::CommandErrorCode::unknown_command));

    const auto events = runCommand(
        *h.runtime,
        "export.events",
        "{\"format\":\"csv\",\"from\":1700000000,\"to\":1700003600}");
    BOOST_TEST(
        (events.error.code != commands::CommandErrorCode::unknown_command));
}
