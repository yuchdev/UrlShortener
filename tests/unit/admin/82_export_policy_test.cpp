#define BOOST_TEST_MODULE admin_export_policy
#include <memory>
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/commands/export_commands.hpp"
#include "url_shortener/admin/service/export_policy.hpp"
#include "url_shortener/admin/service/masking_service.hpp"
#include "url_shortener/admin/service/privacy_policy.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/command_descriptor.hpp"

// Test type: unit (ExportPolicy caps + raw-event permission raise, plus the two
//   export descriptors' declared permission/raise).
// Scenario: export.analytics is a `read` job (available to a read-only
// session);
//   export.events raises to `write` unconditionally (raw-event export is
//   Admin-only); validateRange enforces the pinned 366-day span / epoch / order
//   caps; the per-kind row caps and the 1 MiB inline cap are the documented
//   constants (T-233, perm-raise + caps row of 04-tests).
// Boundaries: exact 366-day span, one second over, from==to, from>to, negative,
//   epoch over 4e9.
// On failure first check: export_policy.cpp (validateRange /
// eventsPermissionFor)
//   and export_commands.cpp (descriptor permission + permission_for wiring).

using url_shortener::admin::ExportCommandDeps;
using url_shortener::admin::ExportPolicy;
using url_shortener::admin::makeExportAnalyticsDescriptor;
using url_shortener::admin::makeExportEventsDescriptor;
using url_shortener::admin::MaskingService;
using url_shortener::admin::PrivacyPolicy;
using url_shortener::commands::ArgsView;
using url_shortener::commands::Permission;

namespace
{

ArgsView empty_args()
{
    // A default-constructed view (no members) is enough for the
    // argument-independent permission raise.
    return ArgsView {};
}

ExportCommandDeps make_deps()
{
    ExportCommandDeps deps;
    deps.masking = std::make_shared<MaskingService>(
        PrivacyPolicy {PrivacyPolicy::Config {}});
    // clicks/audit/clock stay null: descriptor construction never invokes the
    // factory, so no collaborator is dereferenced here.
    return deps;
}

}  // namespace

BOOST_AUTO_TEST_CASE(events_permission_raise_is_write_unconditionally)
{
    const ArgsView args = empty_args();
    BOOST_TEST((ExportPolicy::eventsPermissionFor(args) == Permission::write));
}

BOOST_AUTO_TEST_CASE(analytics_descriptor_is_read_without_raise)
{
    const auto descriptor = makeExportAnalyticsDescriptor(make_deps());
    BOOST_TEST(descriptor.name == "export.analytics");
    BOOST_TEST((descriptor.permission == Permission::read));
    BOOST_TEST(!static_cast<bool>(descriptor.permission_for));
    BOOST_TEST(!descriptor.mutating);
}

BOOST_AUTO_TEST_CASE(events_descriptor_is_read_base_with_write_raise)
{
    const auto descriptor = makeExportEventsDescriptor(make_deps());
    BOOST_TEST(descriptor.name == "export.events");
    BOOST_TEST((descriptor.permission == Permission::read));
    BOOST_REQUIRE(static_cast<bool>(descriptor.permission_for));
    const ArgsView args = empty_args();
    BOOST_TEST((descriptor.permission_for(args) == Permission::write));
    BOOST_TEST(!descriptor.mutating);
}

BOOST_AUTO_TEST_CASE(valid_range_within_every_cap_is_accepted)
{
    std::string error;
    BOOST_TEST(ExportPolicy::validateRange(1000, 2000, &error));
    BOOST_TEST(error.empty());
}

BOOST_AUTO_TEST_CASE(exact_max_span_is_accepted_one_second_over_is_rejected)
{
    std::string error;
    const long long from = 1'000'000;
    BOOST_TEST(ExportPolicy::validateRange(
        from, from + ExportPolicy::k_max_range_seconds, &error));

    error.clear();
    BOOST_TEST(!ExportPolicy::validateRange(
        from, from + ExportPolicy::k_max_range_seconds + 1, &error));
    BOOST_TEST(!error.empty());
}

BOOST_AUTO_TEST_CASE(inverted_and_negative_and_overflow_ranges_rejected)
{
    std::string error;
    BOOST_TEST(!ExportPolicy::validateRange(2000, 1000, &error));  // from > to
    BOOST_TEST(!error.empty());

    error.clear();
    BOOST_TEST(!ExportPolicy::validateRange(-1, 1000, &error));  // negative
    BOOST_TEST(!error.empty());

    error.clear();
    BOOST_TEST(!ExportPolicy::validateRange(
        0, ExportPolicy::k_max_epoch_seconds + 1, &error));  // epoch over cap
    BOOST_TEST(!error.empty());
}

BOOST_AUTO_TEST_CASE(pinned_caps_have_their_documented_values)
{
    BOOST_TEST(ExportPolicy::k_max_range_seconds == 366LL * 24 * 60 * 60);
    BOOST_TEST(ExportPolicy::k_events_row_cap == 50000u);
    BOOST_TEST(ExportPolicy::k_analytics_row_cap == 10000u);
    BOOST_TEST(ExportPolicy::k_max_inline_bytes == 1024u * 1024u);
    BOOST_TEST(ExportPolicy::k_events_page_size == 500u);
}
