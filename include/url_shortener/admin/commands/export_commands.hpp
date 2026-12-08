#pragma once

#include <memory>

// Forward declaration: the default-range clock is borrowed by pointer (global
// namespace, see `core/clock.hpp`), kept out of this seam header.
class IClock;

namespace url_shortener
{
namespace analytics
{
class IClickEventRepository;
}
namespace commands
{
class CommandRegistry;
struct CommandDescriptor;
}  // namespace commands

namespace admin
{

class MaskingService;

/**
 * @brief The collaborators the `export.analytics`/`export.events` job factories
 * and bodies need, bundled so the admin registration can wire them in one call
 * (Task 08.0 subtask 02).
 *
 * Every pointer is **process-wide** (the in-memory click repository outlives
 * every `CommandRuntime` and the process-wide `JobRunner`), so a job body may
 * capture it by raw pointer and still be valid after the submitting runtime and
 * its registry are destroyed (threat model T-87) — exactly the lifetime rule
 * the reused `link.export` follows for its (per-runtime) page source via shared
 * ownership. The masking service is held by shared ownership so a body carries
 * its own copy of the pointer and the service outlives the body.
 *
 * The export job bodies write **no** audit row (D4 completion/failure auditing
 * is done admin-side by `runExportResultRoute`, which knows the job id a body
 * cannot), so no audit repository is a dependency here.
 *
 * Lifetime: @ref clicks and @ref clock must outlive the process-wide
 * `JobRunner` (teardown joins every worker before destroying these); @ref
 * masking is shared-owned by each registered descriptor/body.
 */
struct ExportCommandDeps
{
    ///< The one masking service (built from the process-wide privacy policy),
    ///< shared-owned by the `export.events` factory/bodies so a row is masked
    ///< **exactly** like the live `analytics.link_events` read (contract C5,
    ///< single path). Must be non-null for `export.events`.
    std::shared_ptr<MaskingService> masking;

    ///< The process-wide hot-path click-event repository read by both export
    ///< commands (`GetAggregateStats` for analytics, `ListEvents` for events).
    ///< Non-owning; outlives the `JobRunner`. Must be non-null.
    analytics::IClickEventRepository* clicks = nullptr;

    ///< Clock used **on the caller thread** to resolve the default export range
    ///< (last 24 hours) when `from`/`to` are omitted; non-owning, may be null
    ///< (then a process `SystemClock` is used). The job body never captures it,
    ///< so no off-thread lifetime dependency on a test clock exists.
    const IClock* clock = nullptr;
};

/**
 * @brief Builds the `export.analytics` descriptor: a `read` job returning the
 * per-bucket aggregate rows inline (ADR 0004 §6; Task 08.0 subtask 02).
 *
 * `read` permission (available to a read-only session). Reuses the shipped
 * `IClickEventRepository::GetAggregateStats` read — no export-specific SQL and
 * no hot-path change (requirement 1). The result is
 * `{"rows":n,"data":<string>}` with inline `data` only (the admin runtime has
 * no `allow_paths`, D1); over the row cap or the 1 MiB inline cap the job fails
 * `invalid_request` with no partial body (T-233).
 * @param deps The export collaborators (only @ref ExportCommandDeps::clicks and
 * @ref ExportCommandDeps::clock are read by this command; @ref masking is
 * unused by aggregate export). Captured by value into the descriptor's factory.
 * @return The `export.analytics` command descriptor.
 */
commands::CommandDescriptor makeExportAnalyticsDescriptor(
    const ExportCommandDeps& deps);

/**
 * @brief Builds the `export.events` descriptor: a `read`->`write` job returning
 * masked redirect-event rows inline (ADR 0004 §6; D2; Task 08.0 subtask 02).
 *
 * Base `read` with a `permission_for` raise to `write` (raw-event export is
 * Admin-only; @ref ExportPolicy::eventsPermissionFor). A slug-less dump is
 * allowed under the 366-day range cap and the 50 000-row cap (D2). Every row is
 * serialized through @ref MaskingService::clickEventColumns /
 * @ref admin::appendMaskedClickEventJson, so no `client_id_hash`/`*_hash` is
 * ever emitted (T-220/T-222). Inline `data` only (D1); over the row/inline cap
 * the job fails `invalid_request` with no partial body (T-233).
 * @param deps The export collaborators; @ref ExportCommandDeps::masking and
 * @ref clicks must be non-null. Captured by value into the descriptor's
 * factory.
 * @return The `export.events` command descriptor.
 */
commands::CommandDescriptor makeExportEventsDescriptor(
    const ExportCommandDeps& deps);

/**
 * @brief Registers `export.analytics` and `export.events` into @p registry
 * (Task 08.0 subtask 02; admin-runtime-only, G8/T-227).
 *
 * The single place the new export commands enter a registry. Called **only**
 * from
 * @ref registerAdminCommands when the admin bundle is present, so the public /
 * `cmd` / `serve-stdio` / `tui` registries never contain them and answer
 * `command.not_found` (standing req 9). The reused `link.export` is registered
 * elsewhere (`register_pair_commands`) and is unchanged.
 * @param registry The admin runtime's registry under construction.
 * @param deps The export collaborators (see @ref ExportCommandDeps).
 */
void registerExportCommands(commands::CommandRegistry& registry,
                            const ExportCommandDeps& deps);

}  // namespace admin
}  // namespace url_shortener
