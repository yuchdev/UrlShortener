#include "url_shortener/admin/service/export_policy.hpp"

namespace url_shortener
{
namespace admin
{

commands::Permission ExportPolicy::eventsPermissionFor(
    const commands::ArgsView& /*args*/)
{
    // Raw-event export is Admin-only regardless of the arguments: the raise is
    // unconditional (ADR 0004 §5/§6/§11). `permission_for` is raise-only, so the
    // effective permission becomes max(read, write) == write.
    return commands::Permission::write;
}

bool ExportPolicy::validateRange(long long from_incl,
                                 long long to_incl,
                                 std::string* error)
{
    const auto fail = [&](const char* message) -> bool
    {
        if (error != nullptr) {
            *error = message;
        }
        return false;
    };

    if (from_incl < 0 || to_incl < 0) {
        return fail("range bound must not be negative");
    }
    if (from_incl > k_max_epoch_seconds || to_incl > k_max_epoch_seconds) {
        return fail("range bound out of range");
    }
    if (from_incl > to_incl) {
        return fail("from must not be after to");
    }
    if (to_incl - from_incl > k_max_range_seconds) {
        return fail("range exceeds 366 days");
    }
    return true;
}

}  // namespace admin
}  // namespace url_shortener
