#pragma once

// Shared harness for the Task 08.0 subtask 02 export integration tests. Header
// only (never added to a source list): each test translation unit includes it.
//
// It builds a real admin command runtime (one process-wide JobRunner, the
// `export.analytics`/`export.events` job commands, `job.get`, `system.info`,
// the admin audit sink) and an `AdminCommandEndpoints` over it, then dispatches
// requests directly with an already-resolved caller — bypassing the session
// middleware (CSRF/Host/Content-Type are the middleware's job and are covered
// by their own tests) so each export test exercises only the route + command +
// job path it owns.

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include <boost/beast/http.hpp>
#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/analytics/click_event.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/commands/args_builder.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/commands/envelope.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/observability/logger.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/token_generator.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/inmemory/inmemory_admin_audit_repository.hpp"
#include "url_shortener/storage/memory/in_memory_click_event_repository.hpp"

namespace url_shortener
{
// The process-global in-memory click repository the redirect path writes and
// the admin analytics service + export commands read.
namespace storage::memory
{
class InMemoryClickEventRepository;
}
storage::memory::InMemoryClickEventRepository& analyticsClickRepository();
}  // namespace url_shortener

namespace exporttest
{

namespace bhttp = boost::beast::http;
using namespace url_shortener;

inline const std::string k_csrf_key =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

inline void createAuthSchema(soci::session& db)
{
    db << "CREATE TABLE IF NOT EXISTS app_users ("
          "id TEXT PRIMARY KEY, username TEXT NOT NULL UNIQUE, "
          "password_hash TEXT NOT NULL, control_set TEXT NOT NULL, "
          "is_active INTEGER NOT NULL DEFAULT 1, created_at INTEGER NOT NULL, "
          "updated_at INTEGER NOT NULL, last_login_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_sessions ("
          "id TEXT PRIMARY KEY, user_id TEXT NOT NULL, client_id TEXT NULL, "
          "token_hash TEXT NOT NULL UNIQUE, created_at INTEGER NOT NULL, "
          "expires_at INTEGER NOT NULL, revoked_at INTEGER NULL, "
          "last_used_at INTEGER NULL)";
    db << "CREATE TABLE IF NOT EXISTS auth_audit_log ("
          "id TEXT PRIMARY KEY, client_id TEXT NULL, username TEXT NULL, "
          "user_id TEXT NULL, action TEXT NOT NULL, result TEXT NOT NULL, "
          "reason TEXT NULL, created_at INTEGER NOT NULL)";
}

inline analytics::ClickEvent clickAt(long long epoch,
                                     const std::string& slug,
                                     std::uint16_t status,
                                     const std::string& referrer = {},
                                     const std::string& user_agent = {})
{
    analytics::ClickEvent e;
    e.event_id =
        slug + "-" + std::to_string(epoch) + "-" + std::to_string(status);
    e.occurred_at =
        std::chrono::system_clock::time_point {std::chrono::seconds(epoch)};
    e.slug = slug;
    e.link_id = "lid-" + slug;
    e.domain = "example.test";
    e.status_code = status;
    e.referrer = referrer;
    e.user_agent = user_agent;
    // A non-empty client identifier hash: it must NEVER appear in any export.
    e.client_id_hash = "HASH-" + slug + "-" + std::to_string(epoch);
    return e;
}

///< One submitted export: the HTTP status of the `POST`, the parsed job id
///< (empty when not accepted), and the raw response body.
struct Submitted
{
    int status = 0;
    std::string id;
    std::string body;
};

/**
 * @brief The shared export integration harness (see file header).
 */
struct ExportHarness
{
    soci::session db {soci::sqlite3, ":memory:"};
    UserCredentialsRepository users {db};
    AuthSessionRepository sessions {db};
    PasswordHasher hasher;
    TokenGenerator tokenGen;
    AuthAuditLogRepository authAudit {db};
    AuthBrokerService broker {
        users, sessions, hasher, tokenGen, authAudit, std::chrono::hours(8)};
    storage::inmemory::InMemoryAdminAuditRepository adminAudit;
    observability::Logger logger {"export_test"};
    // The audit repository the sink and the runtime write through: the built-in
    // in-memory trail by default, or a test-supplied repository (e.g. a
    // failure-injecting fake) when one is passed to the constructor. Bound
    // before `sink` so `sink` can reference it.
    storage::IAdminAuditRepository& auditRepo;
    std::shared_ptr<admin::PersistentAuditSink> sink;
    std::shared_ptr<SystemClock> clock = std::make_shared<SystemClock>();
    InMemoryRateLimiter limiter {*clock};
    ServerConfig config;
    app::LinkBackendHandle backend;
    std::shared_ptr<composition::CommandRuntime> runtime;
    std::optional<admin::AdminCommandEndpoints> ep;

    explicit ExportHarness(
        bool wire_audit = true,
        const std::function<void(ServerConfig&)>& configure = {},
        storage::IAdminAuditRepository* audit_repo = nullptr)
        : auditRepo(audit_repo != nullptr ? *audit_repo : adminAudit)
        , sink(std::make_shared<admin::PersistentAuditSink>(auditRepo, logger))
    {
        createAuthSchema(db);
        users.createUser(
            "admin", hasher.hashPassword("secret"), ControlSet::Admin);
        config.admin.csrf_key = k_csrf_key;
        config.admin.port = 9000;
        config.admin.bind_address = "127.0.0.1";
        if (configure) {
            configure(config);
        }

        composition::CommandRuntimeOptions opts;
        admin::AdminRuntimeServices services {&broker};
        if (wire_audit) {
            services.audit = &auditRepo;
        }
        opts.admin = services;
        runtime = std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(config, backend, opts));
        ep.emplace(composition::shareRegistry(runtime),
                   config.admin,
                   clock,
                   wire_audit ? sink : nullptr);
    }

    static commands::CallerContext caller(ControlSet role,
                                          const std::string& principal = "op")
    {
        commands::CallerContext c;
        c.principal = principal;
        c.control_set = role;
        c.transport = "admin";
        return c;
    }

    static bhttp::request<bhttp::string_body> make(bhttp::verb method,
                                                   const std::string& target)
    {
        bhttp::request<bhttp::string_body> r {method, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        return r;
    }

    bhttp::response<bhttp::string_body> post(const std::string& path,
                                             const std::string& json,
                                             const commands::CallerContext& who,
                                             const std::string& session = "s1")
    {
        auto r = make(bhttp::verb::post, path);
        r.set(bhttp::field::content_type, "application/json");
        r.body() = json;
        r.prepare_payload();
        const auto res = ep->dispatch(r, config, false, who, session);
        return res.value();
    }

    bhttp::response<bhttp::string_body> get(const std::string& path,
                                            const commands::CallerContext& who,
                                            const std::string& session = "s1")
    {
        auto r = make(bhttp::verb::get, path);
        const auto res = ep->dispatch(r, config, false, who, session);
        return res.value();
    }

    static std::string extractString(const std::string& body,
                                     const std::string& key)
    {
        const std::string needle = "\"" + key + "\":\"";
        const auto pos = body.find(needle);
        if (pos == std::string::npos) {
            return {};
        }
        const auto start = pos + needle.size();
        const auto end = body.find('"', start);
        return body.substr(start, end - start);
    }

    Submitted submit(const std::string& path,
                     const std::string& json,
                     const commands::CallerContext& who,
                     const std::string& session = "s1")
    {
        const auto res = post(path, json, who, session);
        Submitted s;
        s.status = static_cast<int>(res.result_int());
        s.body = res.body();
        if (s.status == 202) {
            s.id = extractString(s.body, "id");
        }
        return s;
    }

    /**
     * @brief Polls `GET /exports/{id}` as the owner until the job reaches a
     * terminal state, then returns the final result body (the `job.get`
     * record).
     */
    bhttp::response<bhttp::string_body> poll(const std::string& id,
                                             const commands::CallerContext& who,
                                             const std::string& session = "s1")
    {
        for (int i = 0; i < 400; ++i) {
            const auto res = get("/admin/api/v1/exports/" + id, who, session);
            const std::string& body = res.body();
            if (res.result_int() == 200
                && (body.find("\"state\":\"succeeded\"") != std::string::npos
                    || body.find("\"state\":\"failed\"") != std::string::npos
                    || body.find("\"state\":\"cancelled\"")
                        != std::string::npos))
            {
                return res;
            }
            if (res.result_int() != 200) {
                return res;  // an authz/not_found answer is terminal for the
                             // test
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        // Timed out: return the last state read for the assertion to surface.
        return get("/admin/api/v1/exports/" + id, who, session);
    }

    std::size_t adminAuditCount(const std::string& action)
    {
        storage::AdminAuditQuery q;
        q.action = action;
        storage::AdminAuditPage page;
        std::string error;
        adminAudit.query(q, &page, &error);
        return page.total;
    }
};

}  // namespace exporttest
