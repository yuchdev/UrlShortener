#include "url_shortener/admin/commands/admin_command_registration.hpp"

#include <string>
#include <utility>
#include <vector>

#include "url_shortener/admin/commands/analytics_commands.hpp"
#include "url_shortener/admin/commands/audit_commands.hpp"
#include "url_shortener/admin/commands/export_commands.hpp"
#include "url_shortener/admin/commands/identity_commands.hpp"
#include "url_shortener/admin/commands/user_commands.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/utils.hpp"
#include "url_shortener/security/control_set.hpp"

using namespace url_shortener::admin;

void url_shortener::admin::registerAdminCommands(commands::CommandRegistry& registry,
                                                 const AdminRuntimeServices& services,
                                                 AdminAnalyticsService* analytics_service,
                                                 const ExportCommandDeps* export_deps)
{
    commands::CommandDescriptor descriptor;
    descriptor.name = "auth.me";
    descriptor.summary = "Return the current session's identity and role";
    descriptor.permission = commands::Permission::read;
    descriptor.kind = commands::ExecutionKind::sync;
    descriptor.mutating = false;
    descriptor.handler = [](commands::CommandContext& ctx, const commands::ArgsView&) -> commands::CommandResult {
        // Identity comes straight from the session-derived caller (the registry
        // authorized `read` before the handler ran). `permissions[]` is a
        // derived UI hint from the role (ADR 0004 §5), never a backend
        // boundary.
        const ControlSet role = ctx.caller.control_set;
        const std::vector<std::string> perms = permissionsForRole(role);

        std::string result = "{\"username\":";
        result += jsonString(ctx.caller.principal);
        result += ",\"role\":";
        result += jsonString(adminRoleString(role));
        result += ",\"permissions\":[";
        bool first = true;
        for (const std::string& perm : perms) {
            if (!first) {
                result += ",";
            }
            first = false;
            result += jsonString(perm);
        }
        result += "]}";

        commands::CommandResult out;
        out.result_json = std::move(result);
        return out;
    };

    registry.add(std::move(descriptor));

    // `analytics.overview` (ADR 0004 §6/§12) enters here when the runtime built
    // an analytics service; the public runtimes pass nullptr so the command
    // exists only in the admin registry.
    if (analytics_service != nullptr) {
        registry.add(makeAnalyticsOverviewDescriptor(*analytics_service));
        // Per-link analytics (ADR 0004 §6, Task 04.0/02). Admin runtime only,
        // never the public catalog.
        registry.add(makeAnalyticsLinksDescriptor(*analytics_service));
        registry.add(makeAnalyticsLinkDescriptor(*analytics_service));
        registry.add(makeAnalyticsLinkTimeseriesDescriptor(*analytics_service));
        registry.add(makeAnalyticsLinkReferrersDescriptor(*analytics_service));
        registry.add(makeAnalyticsLinkVisitorsDescriptor(*analytics_service));
        registry.add(makeAnalyticsLinkEventsDescriptor(*analytics_service));
    }

    // `user.*` (ADR 0004 §6, Task 07.0) enter here ONLY when the admin runtime
    // wired a user-management service. The public/cmd/stdio/tui runtimes pass
    // no admin bundle (and no user-management service), so `manage_users`
    // commands exist in the admin registry alone and resolve to
    // `command.not_found` everywhere else (T-190).
    if (services.user_management != nullptr) {
        UserManagementService& users = *services.user_management;
        registry.add(makeUserListDescriptor(users));
        registry.add(makeUserCreateDescriptor(users));
        registry.add(makeUserDisableDescriptor(users));
        registry.add(makeUserEnableDescriptor(users));
        registry.add(makeUserResetPasswordDescriptor(users));
        registry.add(makeUserSetRoleDescriptor(users));
    }

    // `audit.list` (ADR 0004 §6, Task 07.0) enters ONLY when the admin runtime
    // wired the audit trail. It is Admin-only (`manage_users`, T-192),
    // read-only, and append-only at the command surface — there is deliberately
    // no audit.update/audit.delete command; retention is time-only and off the
    // command path (T-199). Public/cmd/stdio/tui runtimes pass no admin bundle,
    // so `audit.list` resolves to `command.not_found` everywhere else (T-190).
    if (services.audit != nullptr) {
        registry.add(makeAuditListDescriptor(*services.audit));
    }

    // `visitor.*` (ADR 0004 §6, Task 05.0) enter ONLY when the admin runtime
    // wired the visitor-profile identity repository. Admin-only
    // (`Permission::write`), read-only (non-mutating). Public/cmd/stdio/tui
    // runtimes pass no admin bundle, so the identity explorer exists in the
    // admin registry alone (the generic db.rows browser never reaches the
    // identity tables — they are in k_forbidden_names and register no
    // ITableSource).
    if (services.visitor_profiles != nullptr) {
        storage::IVisitorProfileRepository& repo = *services.visitor_profiles;
        registry.add(makeVisitorListDescriptor(repo));
        registry.add(makeVisitorGetDescriptor(repo));
        registry.add(makeVisitorRelatedDescriptor(repo));
    }

    // `fingerprint.*` (ADR 0004 §6, Task 05.0 subtask 02) enter ONLY when the
    // admin runtime wired the fingerprint identity repository. Admin-only
    // (`Permission::write`), read-only (non-mutating).
    if (services.fingerprints != nullptr) {
        storage::IFingerprintRepository& repo = *services.fingerprints;
        registry.add(makeFingerprintListDescriptor(repo));
        registry.add(makeFingerprintGetDescriptor(repo));
        registry.add(makeFingerprintRelatedDescriptor(repo));
    }

    // `ip.*` (ADR 0004 §6, Task 05.0 subtask 02) enter ONLY when the admin
    // runtime wired the IP-address identity repository. Admin-only, read-only.
    if (services.ip_addresses != nullptr) {
        storage::IIpAddressRepository& repo = *services.ip_addresses;
        registry.add(makeIpListDescriptor(repo));
        registry.add(makeIpGetDescriptor(repo));
        registry.add(makeIpRelatedDescriptor(repo));
    }

    // `export.analytics`/`export.events` (ADR 0004 §6, Task 08.0 subtask 02)
    // enter ONLY when the admin runtime supplied the export collaborators. They
    // are admin-runtime-only, exactly like `user.*`: public/cmd/stdio/tui
    // registries pass no export deps, so the new export commands resolve to
    // `command.not_found` everywhere else (G8/T-227). The reused `link.export`
    // stays available on all transports (url-pair metadata only; no identity
    // PII) and is registered separately by `register_pair_commands`.
    if (export_deps != nullptr) {
        registerExportCommands(registry, *export_deps);
    }
}
