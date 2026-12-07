/**
 * @file main.cpp
 * @brief Application entry point for url_shortener service.
 */
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <boost/asio.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>
#include <url_shortener/admin/commands/admin_command_registration.hpp>
#include <url_shortener/admin/http/admin_router_builder.hpp>
#include <url_shortener/admin/service/admin_audit_retention_job.hpp>
#include <url_shortener/admin/service/admin_auth_service.hpp>
#include <url_shortener/admin/service/admin_auth_store.hpp>
#include <url_shortener/admin/service/identity_retention_job.hpp>
#include <url_shortener/admin/service/persistent_audit_sink.hpp>
#include <url_shortener/analytics/identity_hasher.hpp>
#include <url_shortener/app/app_error.hpp>
#include <url_shortener/app/link_backend.hpp>
#include <url_shortener/cli/admin_create_first_admin.hpp>
#include <url_shortener/cli/cli_parser.hpp>
#include <url_shortener/cli/cmd_dispatch.hpp>
#include <url_shortener/cli/link_command_dispatch.hpp>
#include <url_shortener/cli/serve_stdio_dispatch.hpp>
#include <url_shortener/composition/command_runtime.hpp>
#include <url_shortener/composition/job_runtime.hpp>
#include <url_shortener/composition/link_backend_bootstrap.hpp>
#include <url_shortener/core/clock.hpp>
#include <url_shortener/fingerprint/fingerprint_normalizer.hpp>
#include <url_shortener/fingerprint/risk_score.hpp>
#include <url_shortener/fingerprint/suspicion_analyzer.hpp>
#include <url_shortener/http/admin_http_server.hpp>
#include <url_shortener/observability/logger_factory.hpp>
#include <url_shortener/security/auth_audit_log_repository.hpp>
#include <url_shortener/security/auth_broker_service.hpp>
#include <url_shortener/security/auth_session_repository.hpp>
#include <url_shortener/security/password_hasher.hpp>
#include <url_shortener/security/token_generator.hpp>
#include <url_shortener/security/user_credentials_repository.hpp>
#include <url_shortener/security/user_management_service.hpp>
#include <url_shortener/storage/inmemory/in_memory_rate_limiter.hpp>
#include <url_shortener/storage/sql/sql_admin_analytics_repository.hpp>
#include <url_shortener/storage/sql/sql_admin_audit_repository.hpp>
#include <url_shortener/storage/sql/sql_fingerprint_repository.hpp>
#include <url_shortener/storage/sql/sql_identity_schema.hpp>
#include <url_shortener/storage/sql/sql_ip_address_repository.hpp>
#include <url_shortener/storage/sql/sql_tracking_event_repository.hpp>
#include <url_shortener/storage/sql/sql_visitor_profile_repository.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>
#include <url_shortener/tracking/tracking_ingest_worker.hpp>
#include <url_shortener/uri_map_singleton.hpp>
#include <url_shortener/url_shortener.hpp>

#if URLSHORTENER_WITH_TUI
#    include <url_shortener/tui/tui_entry.hpp>
#endif

using namespace url_shortener;

namespace fs = std::filesystem;
namespace net = boost::asio;
constexpr std::string_view uri_filename = "uri.txt";

/**
 * @brief Process entry point: parse configuration, boot the storage backend,
 * run the CLI or the server, and handle shutdown signals.
 *
 * Startup order (server mode): parse args -> `--help` -> InitLinkBackend
 * (installs the one store) -> install the process-wide command runtime (built
 * from the active handle) -> LinkBackend::mark_serving() -> logging ->
 * io_context + HttpServer -> uri.txt -> server.run() -> io_context.run().
 * Startup order (CLI mode): parse args -> `--help` -> InitLinkBackend ->
 * install the process-wide command runtime -> LinkBackend::mark_serving() ->
 * DispatchLinkCommand -> backend.flush(). InitLinkBackend therefore runs before
 * the runtime is built and before HttpServer/DispatchLinkCommand, so redirect
 * handlers, REST handlers and the CLI all see the same installed store and the
 * one command registry over it (plan.md C11).
 *
 * Shutdown order (every exit path, driven by guard destruction order): the
 * `runtime_cleanup` guard resets the process-wide command runtime first (it
 * borrows the store/repository), then the `backend_cleanup` guard runs
 * LinkBackend::shutdown() - stopping the installed store's background flusher
 * and resetting the holder on this thread while the logger is still alive - and
 * only then does the `backend` handle destruct, releasing the store before its
 * adapters and clock. A `RepositoryLinkStore` is thus never flushed or
 * destroyed during static destruction (carried requirement 5).
 *
 * @param argc Number of CLI arguments.
 * @param argv CLI argument vector.
 * @return int Process exit code (0 on success; 2 on a CLI usage error - a
 * malformed invocation in any mode, reported concisely on stderr with no FATAL
 * log line; 4 on a storage bootstrap failure; 1 on any other unhandled
 * exception).
 */
int main(int argc, char* argv[])
{
    try {
        CliParser cli;
        ParseResult parsed;
        try {
            parsed = cli.parse(argc, argv);
        } catch (const std::exception& e) {
            // Exception boundary for a malformed CLI invocation (user ruling):
            // a usage error must never reach the FATAL `unhandled_exception`
            // handler below. CliParser classifies every command-line usage
            // error (unknown subcommand, unknown `link` verb, unknown flag, a
            // flag missing its value, a bad flag value, a mutually-exclusive
            // flag combination, ...) as a `UsageError`, whose message is
            // already control-sanitized and value-free (never a supplied flag
            // value; threat model T-77 / CWE-117), so echoing what() here can
            // neither leak a secret nor forge a log line.
            //
            // `cmd` keeps its established envelope-style boundary: any parse
            // failure in `cmd` mode (a `UsageError` or, e.g., a `std::runtime_
            // error` from a bad environment variable) is reported as the
            // documented `cmd failed: invalid_request: <reason>` line and exits
            // 2 (docs/commands/README.md). Malformed `cmd` command NAMES and
            // `--arg` operands never reach here at all — the parser carries
            // them through to the dispatcher's `invalid_envelope` envelope.
            //
            // Every OTHER mode (server, `link <verb>`, `serve-stdio`, `tui`)
            // reports a `UsageError` as a concise `error: <message>` line plus
            // a
            // `--help` hint on stderr and exits 2 (bad input), not 1. Any
            // non-usage exception (e.g. the env-var `std::runtime_error`, or a
            // genuinely unexpected failure) is rethrown to the FATAL path below
            // (exit 1), so server-mode startup failures keep today's behavior.
            if (argc >= 2 && std::string(argv[1]) == "cmd") {
                std::cerr << "cmd failed: invalid_request: " << e.what()
                          << '\n';
                return 2;
            }
            if (dynamic_cast<const UsageError*>(&e) != nullptr) {
                std::cerr << "error: " << e.what() << '\n'
                          << "Try 'url_shortener --help' for usage.\n";
                return 2;
            }
            throw;
        }

        if (parsed.help_requested) {
            std::cout << parsed.help_text;
            return 0;
        }

        // Local one-shot `admin-create-first-admin` (ADR 0004 §4): reads the
        // password from stdin and seeds the first admin. Short-circuits here,
        // BEFORE InitLinkBackend / the command runtime / any io_context or
        // listener, so it binds no socket (contract C5) and needs no storage
        // backend. It resolves the SAME admin auth store the server uses, from
        // --admin-data-dir (threat model R16/R17).
        if (parsed.admin_create_first_admin.has_value()) {
            return url_shortener::cli::RunAdminCreateFirstAdmin(
                *parsed.admin_create_first_admin, parsed.config);
        }

        // Storage backend, installed at the one point correct for every mode:
        // after `--help`/flag parsing, before the CLI dispatch and before any
        // HttpServer is constructed (subtask 02.0/12). Without --storage-config
        // (and env) the handle stays inactive and installs nothing, so the path
        // is byte-for-byte today's in-memory default (plan.md C3/C4). `backend`
        // is declared before io_context/server so it is destroyed after them.
        url_shortener::app::LinkBackendHandle backend;
        // RAII cleanup: guarantees LinkBackend::shutdown() runs once on every
        // exit path (normal return, error return, or exception during
        // unwinding) before `backend` destructs. Declared after `backend` so it
        // destructs first (carried requirement 2; see the shutdown order
        // above).
        struct link_backend_cleanup
        {
            ~link_backend_cleanup()
            {
                url_shortener::app::LinkBackend::shutdown();
            }
        } backend_cleanup;
        // RAII cleanup for the process-wide command runtime. Declared AFTER
        // backend_cleanup so it destructs FIRST: the runtime's link service
        // references LinkBackend::store() and its lister holds the active
        // metadata repository, so drop the runtime
        // (reset_process_command_runtime) before LinkBackend::shutdown()
        // retires the store and before `backend` destructs its adapters. A
        // no-op when nothing was installed.
        struct process_runtime_cleanup
        {
            ~process_runtime_cleanup()
            {
                url_shortener::composition::reset_process_command_runtime();
            }
        } runtime_cleanup;
        try {
            backend = url_shortener::app::InitLinkBackend(parsed.config);
        } catch (const std::runtime_error& e) {
            // e.what() is a fixed, value-free message: never a DSN, a path, or
            // raw yaml-cpp output (sanitized in InitLinkBackend, subtask 11).
            std::cerr << e.what() << '\n';
            return url_shortener::cli::ExitCodeForAppError(
                url_shortener::app::AppErrorCode::storage_failure);
        } catch (const std::exception&) {
            // Any other bootstrap failure (e.g. std::logic_error from a
            // malformed redis_address port) still maps to the storage exit
            // code; its what() is not known to be value-free, so print a
            // fixed message instead.
            std::cerr << "storage backend unavailable\n";
            return url_shortener::cli::ExitCodeForAppError(
                url_shortener::app::AppErrorCode::storage_failure);
        }

#if URLSHORTENER_WITH_TUI
        // The interactive `tui` mode needs a real terminal. Refuse a
        // pipe/redirect here — BEFORE the process-wide command/job runtime is
        // built below — so a non-interactive invocation (`url_shortener tui <
        // /dev/null`) emits only its single stderr refusal line and never the
        // job runner's `job_runner_shutdown` teardown log, which would
        // otherwise reach the still-default stderr log sink (BUG-3, 06.0/20
        // smoke). run_tui repeats this check as defense in depth.
        if (parsed.tui.has_value()
            && !url_shortener::tui::tui_stdio_is_interactive())
        {
            std::cerr << "tui: refusing to start without an interactive "
                         "terminal\n";
            return 2;
        }
#endif

        // Build and publish the one process-wide command runtime from the
        // ACTIVE backend handle, before mark_serving() (install asserts
        // !serving) and before any CLI dispatch or HttpServer can serve a
        // command. Every transport (REST now, CLI `cmd` in subtask 13) then
        // shares this one registry over the one installed store, so link.list /
        // db.rows read exactly what link CRUD writes — no split brain under
        // --storage-config. `parsed.config` outlives the runtime:
        // runtime_cleanup resets it on every exit path before `parsed`
        // destructs.
        //
        // File-path capability (threat model T-95, default-deny): the
        // server/REST runtime stays deny, so POST /api/v1/commands refuses a
        // `path`. The local-operator one-shot CLI modes (`cmd`, `link <verb>`)
        // opt in so `link.import`/`link.export` may name a local file; this
        // install serves those dispatchers via acquire_command_runtime.
        // Invariant: a one-shot invocation (`link <verb>`, `cmd <name>` or
        // `serve-stdio`) short-circuits below and never constructs an
        // HttpServer.
        const bool one_shot_mode = parsed.command.has_value()
            || parsed.cmd.has_value() || parsed.serve_stdio.has_value();

        // File-path capability on the INSTALLED runtime (threat model T-95,
        // default-deny): only the one-shot CLI modes that execute file-naming
        // commands THROUGH the installed runtime opt in — `link <verb>` and
        // `cmd` reach `link.import`/`link.export` via acquire_command_runtime.
        // The server/REST runtime stays deny (POST /api/v1/commands refuses a
        // `path`). `serve-stdio` builds its OWN runtime with its own file-path
        // policy (05.0/17) and never uses this installed one, so it is
        // deliberately excluded here; allow_paths == true still implies the
        // process never builds HttpServer.
        const bool installed_runtime_file_ops =
            parsed.command.has_value() || parsed.cmd.has_value();
        url_shortener::composition::CommandRuntimeOptions runtime_options;
        if (installed_runtime_file_ops) {
            runtime_options.file_paths.allow_paths = true;
        }
        url_shortener::composition::install_process_command_runtime(
            std::make_shared<url_shortener::composition::CommandRuntime>(
                url_shortener::composition::build_command_runtime(
                    parsed.config, backend, runtime_options)));

        // Latch "serving" before any request-handling thread can exist (before
        // CLI dispatch and before HttpServer is constructed), so install()/
        // reset() can no longer race a request thread holding store()'s
        // reference (carried requirement 1; threat model T-39).
        url_shortener::app::LinkBackend::mark_serving();

        // One-shot CLI mode: a recognized `link <verb>` short-circuits here,
        // before any io_context/HttpServer is constructed and before uri.txt is
        // loaded, so CLI mode never starts the server (plan.md C4/C5).
        if (parsed.command.has_value()) {
            const int rc = url_shortener::cli::DispatchLinkCommand(
                *parsed.command, parsed.config);
            backend.flush();  // shutdown-only; no-op on the default path.
            return rc;
        }

        // One-shot CLI mode: a recognized `cmd <name>` short-circuits here the
        // same way, running through the shared command registry as the local
        // operator and never constructing an HttpServer (subtask 13; C4/C5).
        if (parsed.cmd.has_value()) {
            const int rc = url_shortener::cli::DispatchCmdCommand(
                *parsed.cmd, parsed.config);
            backend.flush();  // shutdown-only; no-op on the default path.
            return rc;
        }

        // One-shot stdio transport: `serve-stdio` runs the NDJSON stream over
        // stdin/stdout and short-circuits here, before any
        // io_context/HttpServer is constructed and before uri.txt is loaded, so
        // it never starts the server (plan.md C5; subtask 17).
        if (parsed.serve_stdio.has_value()) {
            // Pass the ACTIVE backend handle so serve-stdio's runtime lister
            // reads the configured repository `main` installed (no split store
            // under --storage-config; 05.0/17).
            const int rc = url_shortener::cli::RunServeStdio(
                parsed.config, *parsed.serve_stdio, backend);
            backend.flush();  // shutdown-only; no-op on the default path.
            return rc;
        }

        // tui-mode-begin
        // One-shot interactive terminal UI: `tui` short-circuits here, after
        // the backend bootstrap and before any network listener or data file is
        // touched, so it never starts the server (plan.md C5). run_tui builds
        // the one command runtime from the ACTIVE backend handle (plan.md C11,
        // threat model T-114) - the registry is never built here. With the TUI
        // compiled out the word still parses and fails with a clear message.
        if (parsed.tui.has_value()) {
#if URLSHORTENER_WITH_TUI
            const int rc = url_shortener::tui::run_tui(
                *parsed.tui, parsed.config, backend);
            backend.flush();  // shutdown-only; no-op on the default path.
            return rc;
#else
            std::cerr << "built without TUI support "
                         "(URLSHORTENER_ENABLE_TUI=OFF)\n";
            return 2;
#endif
        }
        // tui-mode-end

        auto& config = parsed.config;
        // Fail closed if logging cannot be initialized: never start the server
        // with an audit/log sink that silently discards or misroutes output.
        // The diagnostic is value-free (it never contains a configured path).
        std::string log_init_error;
        if (!url_shortener::observability::LoggerFactory::Initialize(
                {}, &log_init_error))
        {
            std::cerr << "fatal: logging initialization failed: "
                      << log_init_error << '\n';
            return 1;
        }
        auto logger =
            url_shortener::observability::LoggerFactory::Component("main");
        logger.info("startup_begin");
        if (backend.active()) {
            logger.info("storage_backend", {{"summary", backend.summary()}});
        }
        // Non-secret visibility of the opt-in command API gate (subtask 08/09):
        // never logs peers, tokens or DSNs. When enabled with role admin, warn
        // that admin is granted to loopback peers only - and that behind a
        // same-host reverse proxy every request is loopback, so such
        // deployments should keep role user (threat model T-64/T-65).
        {
            const std::vector<url_shortener::observability::LogField> fields = {
                {"enabled", config.command_api_enabled ? "true" : "false"},
                {"role", config.command_api_role}};
            if (config.command_api_enabled
                && config.command_api_role == "admin")
            {
                logger.warn(
                    "command_api: admin role grants admin to loopback "
                    "peers only; behind a same-host reverse proxy every "
                    "request is loopback, so keep role user there",
                    fields);
            }
            else {
                logger.info("command_api", fields);
            }
        }
        net::io_context io_context;

        // Dedicated loopback admin-console listener (ADR 0004 §1), constructed
        // here — after every one-shot short-circuit — and ONLY when
        // --admin-enabled, so cmd/tui/serve-stdio bind nothing (contract C5).
        // All auth-stack objects are declared in dependency order so they
        // destruct after `admin_server` (which references the auth service and
        // registry). The auth SQLite store and its schema are a 01.0/05-owned
        // seam; this subtask wires the listener against it.
        std::unique_ptr<admin::AdminAuthStore> admin_store;
        std::unique_ptr<storage::sql::SqlAdminAuditRepository> admin_audit_repo;
        std::unique_ptr<storage::sql::SqlAdminAnalyticsRepository>
            admin_analytics_repo;
        // Task 05.0: the visitor-profile identity repository backing
        // `visitor.*`. (The identity retention job is declared with the audit
        // retention job below so it is torn down — thread joined — before the
        // sink it borrows.)
        std::unique_ptr<storage::sql::SqlVisitorProfileRepository>
            admin_visitor_repo;
        // Task 05.0 subtask 02: the fingerprint + IP identity repositories
        // backing `fingerprint.*`/`ip.*`, over the same admin store.
        std::unique_ptr<storage::sql::SqlFingerprintRepository>
            admin_fingerprint_repo;
        std::unique_ptr<storage::sql::SqlIpAddressRepository> admin_ip_repo;
        // The one persistent audit sink, constructed explicitly here (shared
        // ownership) and passed to BOTH the admin command runtime and the
        // transport auth stack, so the transport audit trail can never silently
        // vanish behind a failed recovery cast (ADR 0004 §8). Declared after
        // the repository it borrows so it destructs first.
        std::shared_ptr<admin::PersistentAuditSink> admin_audit_sink;
        std::unique_ptr<UserCredentialsRepository> admin_users;
        std::unique_ptr<AuthSessionRepository> admin_sessions;
        std::unique_ptr<AuthAuditLogRepository> admin_audit;
        PasswordHasher admin_hasher;
        TokenGenerator admin_tokengen;
        std::unique_ptr<AuthBrokerService> admin_broker;
        SystemClock admin_clock;
        std::unique_ptr<InMemoryRateLimiter> admin_login_limiter;
        // The console-user lifecycle service (Task 07.0), declared before
        // `admin_runtime` so it is destroyed AFTER the registry whose `user.*`
        // handlers borrow it, and after `admin_users`/`admin_sessions`/
        // `admin_audit` (declared earlier) which it borrows.
        std::unique_ptr<UserManagementService> admin_user_mgmt;
        std::unique_ptr<composition::CommandRuntime> admin_runtime;
        std::unique_ptr<admin::AdminAuthService> admin_auth_service;
        std::unique_ptr<AdminHttpServer> admin_server;
        // Audit-retention plumbing (Task 07.0, T-194). The retention job
        // deletes from BOTH trails on its OWN dedicated thread.
        // `admin_audit_repo` owns its own SQLite connection (mutex-serialized
        // with appends), so the admin trail reuses it. The broker's
        // `auth_audit_log`, however, is written through `admin_audit` over the
        // admin request-path session, so the job must delete it through a
        // SEPARATE connection
        // (`admin_retention_auth_session`) to avoid racing the admin thread.
        // The job is declared LAST so it is destroyed FIRST — its destructor
        // joins the retention thread before any trail, session or sink it
        // borrows is torn down.
        std::unique_ptr<soci::session> admin_retention_auth_session;
        std::unique_ptr<AuthAuditLogRepository> admin_retention_auth_log;
        std::unique_ptr<admin::AdminAuditRetentionJob>
            admin_audit_retention_job;
        // Declared after the sink/runtime it borrows so its thread is joined
        // (destructor) before the sink is destroyed (Task 05.0, T-179).
        std::unique_ptr<admin::IdentityRetentionJob>
            admin_identity_retention_job;

        // ---- Public tracking ingest write pipeline (Task 06.0 subtask 06)
        // ---- Declared here (outer scope) so the whole pipeline destructs in
        // reverse: the service first (borrows only the queue), then the worker
        // (its destructor joins the drain thread), THEN the writer repos +
        // queue it borrows, and the identity hasher/analyzer last — so the
        // drain thread is always joined before anything it touches is torn
        // down. The worker uses WRITER-DEDICATED SQL identity repos (their own
        // connections, a short busy_timeout) distinct from the admin read-side
        // repos above (D5/T-207).
        SystemClock tracking_clock;
        fingerprint::FingerprintNormalizer tracking_normalizer;
        std::unique_ptr<analytics::IdentityHasher> tracking_hasher;
        std::unique_ptr<fingerprint::SuspicionAnalyzer> tracking_analyzer;
        std::unique_ptr<storage::sql::SqlVisitorProfileRepository>
            tracking_visitor_repo;
        std::unique_ptr<storage::sql::SqlFingerprintRepository>
            tracking_fingerprint_repo;
        std::unique_ptr<storage::sql::SqlIpAddressRepository> tracking_ip_repo;
        std::unique_ptr<storage::sql::SqlTrackingEventRepository>
            tracking_event_repo;
        std::unique_ptr<tracking::BoundedTrackingQueue> tracking_queue;
        std::unique_ptr<tracking::TrackingIngestWorker> tracking_worker;
        std::unique_ptr<tracking::TrackingIngestService> tracking_service;
        tracking::TrackingIngestService* tracking_service_ptr = nullptr;

        // The admin auth store + identity/tracking schema are constructed
        // BEFORE HttpServer so the tracking writer can open writer-dedicated
        // connections to the same 0600 file and the public router can be
        // injected with a live ingest service. The admin listener block below
        // REUSES this same store.
        if (config.admin.enabled) {
            // cli_parser already enforced data_dir is set when admin is
            // enabled. Constructing may throw AdminAuthStoreError (FATAL
            // boundary below).
            admin_store =
                std::make_unique<admin::AdminAuthStore>(config.admin.data_dir);
            // The hash-only identity + tracking schema (migration
            // 007_admin_identity): applied once here by the single owner before
            // any identity repository (admin read-side or tracking writer)
            // serves traffic. Idempotent and atomic.
            storage::sql::SqlIdentitySchema::Bootstrap(admin_store->session(),
                                                       /*is_postgres=*/false);
        }

        // Tracking force-off gate (ADR 0004 §10; T-217). Enabling tracking
        // without --admin-enabled (no identity store) forces it off with a
        // clear, salt-free startup message; the public server still starts. In
        // admin mode the non-default salt is already required fatally, so the
        // hasher is usable; as belt-and-suspenders, an unusable salt also
        // forces tracking off (the worker is never constructed). When off, the
        // ingest service is null and the tracking routes are not registered
        // (answer unmatched).
        if (config.fingerprint.tracking_enabled && !config.admin.enabled) {
            logger.warn("tracking_forced_off",
                        {{"component", "url_shortener"},
                         {"reason",
                          "fingerprint tracking requires --admin-enabled; "
                          "tracking disabled, public server still starts"}});
        }
        else if (config.fingerprint.tracking_enabled && config.admin.enabled) {
            tracking_hasher = std::make_unique<analytics::IdentityHasher>(
                config.analytics_client_hash_salt);
            if (!tracking_hasher->usable()) {
                tracking_hasher.reset();
                logger.warn("tracking_forced_off",
                            {{"component", "url_shortener"},
                             {"reason",
                              "identity hash salt is unusable; tracking "
                              "disabled, public server still starts"}});
            }
            else {
                const int busy_ms = static_cast<int>(
                    config.fingerprint.tracking_busy_timeout_ms);
                tracking_visitor_repo =
                    std::make_unique<storage::sql::SqlVisitorProfileRepository>(
                        admin_store->path(), busy_ms);
                tracking_fingerprint_repo =
                    std::make_unique<storage::sql::SqlFingerprintRepository>(
                        admin_store->path(), busy_ms);
                tracking_ip_repo =
                    std::make_unique<storage::sql::SqlIpAddressRepository>(
                        admin_store->path(), busy_ms);
                tracking_event_repo =
                    std::make_unique<storage::sql::SqlTrackingEventRepository>(
                        admin_store->path(), busy_ms);
                fingerprint::RiskThresholds thresholds;
                thresholds.medium = config.fingerprint.risk_medium;
                thresholds.high = config.fingerprint.risk_high;
                thresholds.critical = config.fingerprint.risk_critical;
                tracking_analyzer =
                    std::make_unique<fingerprint::SuspicionAnalyzer>(
                        thresholds);
                tracking_queue =
                    std::make_unique<tracking::BoundedTrackingQueue>(
                        config.fingerprint.tracking_queue_capacity);
                tracking_worker =
                    std::make_unique<tracking::TrackingIngestWorker>(
                        *tracking_queue,
                        *tracking_visitor_repo,
                        *tracking_fingerprint_repo,
                        *tracking_ip_repo,
                        *tracking_event_repo,
                        *tracking_hasher,
                        tracking_normalizer,
                        *tracking_analyzer,
                        url_shortener::app::LinkBackend::store(),
                        tracking_clock,
                        config.fingerprint.tracking_batch_size,
                        std::chrono::milliseconds(
                            config.fingerprint.tracking_flush_interval_ms));
                tracking_worker->start();
                tracking_service =
                    std::make_unique<tracking::TrackingIngestService>(
                        *tracking_queue);
                tracking_service_ptr = tracking_service.get();
                logger.info("tracking_enabled",
                            {{"component", "url_shortener"}});
            }
        }

        // Public HTTP/HTTPS server, injected with the tracking ingest service
        // (null when tracking is off, so the tracking routes are not
        // registered).
        HttpServer server(io_context, config, tracking_service_ptr);

        if (config.admin.enabled) {
            // The authoritative admin auth store and the hash-only identity +
            // tracking schema (migration 007_admin_identity, ADR 0004 §12) were
            // already constructed and bootstrapped ABOVE (before HttpServer, so
            // the tracking writer could open its own connections to the same
            // 0600 file). This block REUSES that same `admin_store`.
            // The unified admin_audit_log trail (ADR 0004 §8), on the same file
            // the auth store opened. It self-bootstraps its table.
            admin_audit_repo =
                std::make_unique<storage::sql::SqlAdminAuditRepository>(
                    admin_store->path());
            // Construct the persistent sink once, over the unified trail, and
            // share it with the command runtime (via CommandRuntimeOptions) and
            // the transport auth stack below — no post-build recovery cast.
            admin_audit_sink = std::make_shared<admin::PersistentAuditSink>(
                *admin_audit_repo,
                observability::LoggerFactory::Component("admin_audit"));
            admin_users = std::make_unique<UserCredentialsRepository>(
                admin_store->session());
            admin_sessions =
                std::make_unique<AuthSessionRepository>(admin_store->session());
            admin_audit = std::make_unique<AuthAuditLogRepository>(
                admin_store->session());
            admin_broker = std::make_unique<AuthBrokerService>(
                *admin_users,
                *admin_sessions,
                admin_hasher,
                admin_tokengen,
                *admin_audit,
                std::chrono::seconds(config.admin.session_absolute_seconds));
            admin_login_limiter =
                std::make_unique<InMemoryRateLimiter>(admin_clock);

            // The admin listener's own registry: the ONE builder, with the
            // admin options set so auth.me is registered (contract C11) and the
            // PersistentAuditSink is installed over admin_audit_log in place of
            // the LoggerAuditSink (ADR 0004 §8). The public process-wide
            // runtime stays admin-free and keeps the logger sink.
            // The admin-analytics identity/risk reads (ADR 0004 §12). The SQL
            // adapter returns the zero-state until migration 007_admin_identity
            // (Tasks 05.0/06.0) creates the identity/tracking tables, so it is
            // safe to construct over the admin store's path now; the real joins
            // and DSN land with those tasks. `analytics.overview` therefore
            // reports correct real redirect totals + zero identity/risk totals.
            admin_analytics_repo =
                std::make_unique<storage::sql::SqlAdminAnalyticsRepository>(
                    admin_store->path());
            // The visitor-profile identity repository (Task 05.0), over the
            // same admin store (its own connection). The schema was
            // bootstrapped above, so its reads are correct zero-state until
            // Task 06.0 writes.
            admin_visitor_repo =
                std::make_unique<storage::sql::SqlVisitorProfileRepository>(
                    admin_store->path());
            // The fingerprint + IP identity repositories (Task 05.0 subtask
            // 02), each over its own connection to the same admin store. Reads
            // are correct zero-state until Task 06.0 writes.
            admin_fingerprint_repo =
                std::make_unique<storage::sql::SqlFingerprintRepository>(
                    admin_store->path());
            admin_ip_repo =
                std::make_unique<storage::sql::SqlIpAddressRepository>(
                    admin_store->path());

            // The console-user service reuses the shipped credential/session
            // repositories and the first-admin `BEGIN IMMEDIATE` pattern over
            // the SAME admin auth store session (Task 07.0, T-186/T-187).
            admin_user_mgmt =
                std::make_unique<UserManagementService>(*admin_users,
                                                        admin_hasher,
                                                        *admin_audit,
                                                        *admin_sessions,
                                                        admin_store->session());

            composition::CommandRuntimeOptions admin_opts;
            url_shortener::admin::AdminRuntimeServices admin_services;
            admin_services.broker = admin_broker.get();
            admin_services.audit = admin_audit_repo.get();
            admin_services.analytics = admin_analytics_repo.get();
            admin_services.clock = &admin_clock;
            // `user.*` are registered ONLY here (admin runtime); public/cmd/
            // stdio/tui runtimes pass no admin bundle (T-190).
            admin_services.user_management = admin_user_mgmt.get();
            // `visitor.*` are registered ONLY here (admin runtime), Admin-only.
            admin_services.visitor_profiles = admin_visitor_repo.get();
            // `fingerprint.*`/`ip.*` are registered ONLY here, Admin-only (Task
            // 05.0 subtask 02).
            admin_services.fingerprints = admin_fingerprint_repo.get();
            admin_services.ip_addresses = admin_ip_repo.get();
            admin_opts.admin = admin_services;
            // Install the explicitly-constructed persistent sink on the admin
            // runtime's registry (an injected sink wins over the audit-repo
            // fallback in build_command_runtime), so the one sink persists
            // every mutating admin command AND the transport auth events (C11).
            admin_opts.audit_sink = admin_audit_sink;
            admin_runtime = std::make_unique<composition::CommandRuntime>(
                composition::build_command_runtime(
                    config, backend, admin_opts));

            admin_auth_service =
                std::make_unique<url_shortener::admin::AdminAuthService>(
                    *admin_broker,
                    *admin_login_limiter,
                    config.admin.login_rate_limit,
                    config.admin.login_rate_window_seconds);

            // Transport auth events also flow into the one trail with a hashed
            // peer (ADR 0004 §8, R16): route login auditing (login
            // success/failure/throttled) AND the middleware deny events
            // (permission_denied) through the same explicitly-owned sink. The
            // peer is HMAC'd with the process hash salt - never a raw IP, never
            // X-Forwarded-For.
            admin_auth_service->setAuditTrail(
                *admin_audit_sink, config.analytics_client_hash_salt);

            url_shortener::admin::AdminRouter admin_router =
                url_shortener::admin::AdminRouterBuilder::buildAdminRouter(
                    *admin_auth_service,
                    *admin_runtime->registry,
                    config.admin,
                    admin_audit_sink.get(),
                    config.analytics_client_hash_salt);
            // The admin listener runs on its OWN io_context + dedicated thread
            // (threat model IMPL-3), so its login PBKDF2/SQLite never blocks
            // the public redirect fast path driven by this `io_context`.
            admin_server = std::make_unique<AdminHttpServer>(
                config, std::move(admin_router));
            admin_server->run();
            // Never log the CSRF key (secret, T-146/R18); only the bind
            // address/port are non-secret.
            logger.info("admin_listener_started",
                        {{"bind_address", config.admin.bind_address},
                         {"port", std::to_string(config.admin.port)}});

            // Audit retention (Task 07.0, T-194). The broker's auth_audit_log
            // is deleted through a SEPARATE connection to the admin store so a
            // retention delete never races the admin thread's shared session;
            // set a busy_timeout so a transient cross-connection writer lock
            // waits instead of failing. The admin_audit_log trail reuses
            // admin_audit_repo (its own connection, mutex-serialized). The job
            // runs on its own dedicated thread (hourly), with small bounded
            // batches so a pass never blocks admin request handling.
            admin_retention_auth_session = std::make_unique<soci::session>(
                soci::sqlite3, admin_store->path());
            *admin_retention_auth_session << "PRAGMA busy_timeout = 5000;";
            admin_retention_auth_log = std::make_unique<AuthAuditLogRepository>(
                *admin_retention_auth_session);
            constexpr std::size_t k_retention_batch = 500;
            admin_audit_retention_job =
                std::make_unique<admin::AdminAuditRetentionJob>(
                    *admin_audit_repo,
                    *admin_retention_auth_log,
                    *admin_audit_sink,
                    config.admin.admin_audit_retention_days,
                    k_retention_batch);
            admin_audit_retention_job->start(std::chrono::hours(1));

            // Identity retention (Task 05.0, T-179): deletes aged tracking rows
            // (tracking_event / fingerprint_signal /
            // fingerprint_regeneration_event) on its own dedicated connection +
            // thread, in bounded batches, writing one count-only summary row
            // per pass. Identity summaries are retained while referenced. The
            // flag floor (7 days) was enforced at startup by the CLI parser.
            admin_identity_retention_job =
                std::make_unique<admin::IdentityRetentionJob>(
                    admin_store->path(),
                    *admin_audit_sink,
                    config.admin.admin_identity_retention_days,
                    k_retention_batch);
            admin_identity_retention_job->start(std::chrono::hours(1));
        }

        if (fs::exists(uri_filename)) {
            UriMapSingleton::getInstance().deserialize(
                std::string(uri_filename));
            logger.info("data_loaded", {{"path", std::string(uri_filename)}});
        }
        else {
            logger.info("data_file_missing",
                        {{"path", std::string(uri_filename)}});
        }

        server.run();

#if defined(__unix__) || defined(__APPLE__)
        net::signal_set signals(io_context, SIGINT, SIGTERM, SIGHUP);
#else
        net::signal_set signals(io_context, SIGINT, SIGTERM);
#endif
        auto signal_handler = std::make_shared<
            std::function<void(const boost::system::error_code&, int)>>();
        *signal_handler =
            [&](const boost::system::error_code& ec, int signal_number)
        {
            if (ec) {
                return;
            }
#if defined(__unix__) || defined(__APPLE__)
            if (signal_number == SIGHUP) {
                try {
                    server.reloadTlsContext();
                } catch (const std::exception& ex) {
                    logger.error("tls_reload_failed", {{"error", ex.what()}});
                }
                signals.async_wait(*signal_handler);
                return;
            }
#endif
            server.stop();
            if (admin_server) {
                admin_server->stop();
            }
            // Stop the tracking drain thread before the link store / backend is
            // flushed, so no worker-thread slug lookup races teardown. A no-op
            // when tracking is off; the worker destructor also stops it.
            if (tracking_worker) {
                tracking_worker->stop();
            }
            UriMapSingleton::getInstance().serialize(std::string(uri_filename));
            // Drain (bounded), cancel and join the process-wide job runner
            // before flushing the backend, so an in-flight import/export job
            // finishes or is cancelled while its service dependencies are still
            // alive (05.0/20; order per 02.0/12: stop -> drain jobs -> flush).
            url_shortener::composition::shutdown_process_job_runtime(
                std::chrono::seconds(30));
            backend.flush();  // persist pending redirect counters before stop.
            io_context.stop();
        };
        signals.async_wait(*signal_handler);

        io_context.run();
    } catch (const std::exception& e) {
        auto logger =
            url_shortener::observability::LoggerFactory::Component("main");
        logger.fatal("unhandled_exception", {{"error", e.what()}});
        return 1;
    }

    return 0;
}
