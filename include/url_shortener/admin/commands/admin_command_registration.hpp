#pragma once

// Forward declaration: the admin runtime bundle references the credential
// broker by non-owning pointer, so this header stays free of security headers
// (it is pulled in by the composition seam `command_runtime.hpp`).
class AuthBrokerService;

// Forward declaration: the admin runtime bundle references the user-management
// service (Task 07.0) by non-owning pointer; the service itself bundles the
// session revocation and the store session handle it needs.
class UserManagementService;

// The default-range clock lives in the global namespace (see `core/clock.hpp`);
// forward-declared so this seam header stays free of clock definitions.
class IClock;

namespace url_shortener
{

namespace commands
{
class CommandRegistry;
}  // namespace commands

namespace storage
{
class IAdminAuditRepository;
class IAdminAnalyticsRepository;
class IVisitorProfileRepository;
class IFingerprintRepository;
class IIpAddressRepository;
}  // namespace storage

namespace admin
{
class AdminAnalyticsService;
struct ExportCommandDeps;

/**
 * @brief The admin service/repository dependencies the admin command runtime
 * needs, bundled so `build_command_runtime` can register admin descriptors
 * (ADR 0004 §1).
 *
 * Carried by `composition::CommandRuntimeOptions::admin`. Present **only** for
 * the admin listener's runtime; the public REST/CLI/TUI/stdio runtimes pass no
 * admin options, so their registries never contain admin commands at all. In
 * this subtask (01.0/02) only `auth.me` is registered, which needs no member;
 * @ref broker is carried for the later `user.*`/analytics tasks that extend
 * @ref registerAdminCommands.
 *
 * Lifetime: every pointer is non-owning and must outlive the built runtime and
 * its registry.
 */
struct AdminRuntimeServices
{
    ///< The credential/session broker, non-owning; must outlive the runtime.
    ///< Unused by `auth.me`; wired for the later admin commands.
    AuthBrokerService* broker = nullptr;

    ///< The unified admin audit trail, non-owning; must outlive the runtime.
    ///< When set (and no explicit `CommandRuntimeOptions::audit_sink` was
    ///< injected), `build_command_runtime` installs an
    ///< `admin::PersistentAuditSink` over it so every mutating admin command is
    ///< persisted into `admin_audit_log` (ADR 0004 §8). When null the admin
    ///< runtime keeps the default `LoggerAuditSink`.
    storage::IAdminAuditRepository* audit = nullptr;

    ///< The admin-analytics identity/risk reads (ADR 0004 §12), non-owning;
    ///< must outlive the runtime. Backs the `analytics.overview` identity/risk
    ///< overlays. When null, `build_command_runtime` substitutes an owned,
    ///< default (zero-state) in-memory adapter so `analytics.overview` is still
    ///< registered and returns correct zero totals.
    storage::IAdminAnalyticsRepository* analytics = nullptr;

    ///< Clock used for the `analytics.overview` default range (last 24 hours),
    ///< non-owning; must outlive the runtime. When null,
    ///< `build_command_runtime` uses a process-static `SystemClock`. Inject a
    ///< `ManualClock` for deterministic default-range tests.
    const IClock* clock = nullptr;

    ///< The console-user lifecycle service backing the `user.*` commands (Task
    ///< 07.0), non-owning; must outlive the runtime. When non-null,
    ///< @ref registerAdminCommands registers `user.*` bound to it; when null
    ///< the admin runtime has no `user.*` commands. Public runtimes always
    ///< leave it null, so `manage_users` is registered ONLY in the admin
    ///< runtime (T-190). The service itself bundles the session-revocation and
    ///< store-session handle it needs.
    UserManagementService* user_management = nullptr;

    ///< The visitor-profile identity repository backing the `visitor.*`
    ///< commands (Task 05.0), non-owning; must outlive the runtime. When
    ///< non-null,
    ///< @ref registerAdminCommands registers `visitor.list`/`visitor.get`/
    ///< `visitor.related` bound to it (Admin-only); when null the admin runtime
    ///< has no `visitor.*` commands. Public runtimes leave it null, so the
    ///< identity explorer is registered ONLY in the admin runtime.
    storage::IVisitorProfileRepository* visitor_profiles = nullptr;

    ///< The fingerprint identity repository backing the `fingerprint.*`
    ///< commands (Task 05.0 subtask 02), non-owning; must outlive the runtime.
    ///< When non-null, @ref registerAdminCommands registers `fingerprint.list`/
    ///< `fingerprint.get`/`fingerprint.related` bound to it (Admin-only); null
    ///< in the public runtimes, so those commands exist only in the admin
    ///< registry.
    storage::IFingerprintRepository* fingerprints = nullptr;

    ///< The IP-address identity repository backing the `ip.*` commands (Task
    ///< 05.0 subtask 02), non-owning; must outlive the runtime. When non-null,
    ///< @ref registerAdminCommands registers `ip.list`/`ip.get`/`ip.related`
    ///< bound to it (Admin-only); null in the public runtimes.
    storage::IIpAddressRepository* ip_addresses = nullptr;
};

/**
 * @brief Registers the admin command descriptors into @p registry (the one
 * registry, contract C11).
 *
 * The single place admin descriptors enter the registry. In this subtask it
 * registers only `auth.me` (a `read` sync command that reflects the session
 * caller as `{username, role, permissions[]}`; the transport adds
 * `csrf_token`). Later tasks (03.0-08.0) extend this function append-only with
 * their descriptors. Called by `build_command_runtime` **only** when
 * `options.admin` is present.
 * @param registry The registry under construction; must not already contain an
 * `auth.me` descriptor.
 * @param services The admin dependency bundle (see @ref AdminRuntimeServices).
 * In this subtask @ref registerAdminCommands itself dereferences **neither**
 * member: the only registered command, `auth.me`, reflects the session-derived
 * `CallerContext` the transport already produced, so it needs no collaborator.
 * The two pointers are carried for consumers outside this function: @ref
 * AdminRuntimeServices::audit is read by `build_command_runtime` to install the
 * `PersistentAuditSink`, and @ref AdminRuntimeServices::broker is reserved for
 * the later `user.*` descriptor tasks (07.0) that extend this function.
 * Whichever pointers a caller populates must outlive the registry.
 * @param analytics_service The analytics service `build_command_runtime`
 * constructed for this runtime, or `nullptr`. When non-null, this function also
 * registers the `analytics.overview` command bound to it (ADR 0004 §6); the
 * service must outlive the registry. The public runtimes pass `nullptr`, so
 * `analytics.overview` exists only in the admin registry.
 * @param export_deps The export-command collaborators (Task 08.0 subtask 02),
 * or `nullptr`. When non-null, this function also registers `export.analytics`
 * and `export.events` into the registry (admin-runtime-only, G8/T-227); the
 * public runtimes pass `nullptr`, so those commands resolve to
 * `command.not_found` everywhere else. The reused `link.export` is registered
 * elsewhere and is unaffected. The pointed-to deps and everything they
 * reference must outlive the process-wide `JobRunner`.
 */
void registerAdminCommands(commands::CommandRegistry& registry,
                           const AdminRuntimeServices& services,
                           AdminAnalyticsService* analytics_service = nullptr,
                           const ExportCommandDeps* export_deps = nullptr);

}  // namespace admin
}  // namespace url_shortener
