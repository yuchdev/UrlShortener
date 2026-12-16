#include "url_shortener/admin/core/admin_stack.hpp"

#include <chrono>
#include <stdexcept>
#include <utility>

#include "url_shortener/admin/commands/admin_command_registration.hpp"
#include "url_shortener/admin/http/admin_router_builder.hpp"
#include "url_shortener/admin/service/admin_auth_service.hpp"
#include "url_shortener/admin/service/admin_auth_store.hpp"
#include "url_shortener/admin/service/persistent_audit_sink.hpp"
#include "url_shortener/app/link_backend.hpp"
#include "url_shortener/composition/command_runtime.hpp"
#include "url_shortener/composition/link_backend_bootstrap.hpp"
#include "url_shortener/http/admin_http_server.hpp"
#include "url_shortener/observability/logger_factory.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/auth_broker_service.hpp"
#include "url_shortener/security/auth_session_repository.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/security/user_management_service.hpp"
#include "url_shortener/storage/inmemory/in_memory_rate_limiter.hpp"
#include "url_shortener/storage/sql/sql_admin_analytics_repository.hpp"
#include "url_shortener/storage/sql/sql_admin_audit_repository.hpp"
#include "url_shortener/storage/sql/sql_fingerprint_repository.hpp"
#include "url_shortener/storage/sql/sql_ip_address_repository.hpp"
#include "url_shortener/storage/sql/sql_visitor_profile_repository.hpp"

namespace url_shortener
{
namespace admin
{

AdminStack::AdminStack(const ServerConfig& config, std::shared_ptr<AdminAuthStore> store)
    : _config(config)
    , _store(std::move(store))
{
}

std::unique_ptr<AdminStack> AdminStack::create(const ServerConfig& config,
                                               const app::LinkBackendHandle& backend,
                                               std::shared_ptr<AdminAuthStore> store,
                                               AdminStackOptions options)
{
    if (!store) {
        throw std::invalid_argument("AdminStack: admin auth store is null");
    }
    // Private constructor: build through `new`, never std::make_unique.
    std::unique_ptr<AdminStack> stack(new AdminStack(config, std::move(store)));
    AdminStack& s = *stack;
    const AdminConfig& admin = config.admin;

    // The unified admin_audit_log trail (ADR 0004 §8) on the auth store file,
    // and the ONE persistent sink shared by the command runtime and the
    // transport auth stack.
    s._audit_repo = std::make_shared<storage::sql::SqlAdminAuditRepository>(s._store->path());
    s._audit_sink = std::make_shared<PersistentAuditSink>(*s._audit_repo,
                                                          observability::LoggerFactory::Component("admin_audit"));

    // Credential/session/audit-log repositories over the store session, and
    // the broker over them.
    s._users = std::make_unique<UserCredentialsRepository>(s._store->session());
    s._sessions = std::make_unique<AuthSessionRepository>(s._store->session());
    s._auth_audit = std::make_unique<AuthAuditLogRepository>(s._store->session());
    s._broker = std::make_unique<AuthBrokerService>(*s._users,
                                                    *s._sessions,
                                                    s._hasher,
                                                    s._token_generator,
                                                    *s._auth_audit,
                                                    std::chrono::seconds(admin.session_absolute_seconds));

    s._clock = options.clock ? std::move(options.clock) : std::make_shared<SystemClock>();
    s._login_limiter = std::make_unique<InMemoryRateLimiter>(*s._clock);

    // Admin-analytics + identity read repositories, each over its own
    // connection to the same store (schema bootstrapped by `main`).
    s.analytics_repo_ = std::make_unique<storage::sql::SqlAdminAnalyticsRepository>(s._store->path());
    s.visitor_repo_ = std::make_unique<storage::sql::SqlVisitorProfileRepository>(s._store->path());
    s.fingerprint_repo_ = std::make_unique<storage::sql::SqlFingerprintRepository>(s._store->path());
    s.ip_repo_ = std::make_unique<storage::sql::SqlIpAddressRepository>(s._store->path());

    s.user_mgmt_ = std::make_unique<UserManagementService>(
        *s._users, s._hasher, *s._auth_audit, *s._sessions, s._store->session());

    // The admin runtime: the ONE builder with the admin bundle (contract C11)
    // and the explicit persistent sink installed on its registry.
    composition::CommandRuntimeOptions runtime_opts;
    AdminRuntimeServices services;
    services.broker = s._broker.get();
    services.audit = s._audit_repo.get();
    services.analytics = s.analytics_repo_.get();
    services.clock = s._clock.get();
    services.user_management = s.user_mgmt_.get();
    services.visitor_profiles = s.visitor_repo_.get();
    services.fingerprints = s.fingerprint_repo_.get();
    services.ip_addresses = s.ip_repo_.get();
    runtime_opts.admin = services;
    runtime_opts.audit_sink = s._audit_sink;
    s.runtime_ = std::make_shared<composition::CommandRuntime>(
        composition::build_command_runtime(config, backend, runtime_opts));

    s.auth_service_ = std::make_shared<AdminAuthService>(
        *s._broker, *s._login_limiter, admin.login_rate_limit, admin.login_rate_window_seconds);
    // Transport auth events flow into the same trail with an HMAC'd peer.
    s.auth_service_->setAuditTrail(s._audit_sink, config.analytics_client_hash_salt);

    // The router co-owns the service, the registry (aliased onto the whole
    // runtime), the sink and the clock; the server owns the router.
    AdminRouter router = AdminRouterBuilder::buildAdminRouter(s.auth_service_,
                                                              composition::shareRegistry(s.runtime_),
                                                              admin,
                                                              s._audit_sink,
                                                              config.analytics_client_hash_salt,
                                                              s._clock);
    s.server_ = std::make_unique<AdminHttpServer>(config, std::move(router));
    return stack;
}

AdminStack::~AdminStack()
{
    // Join the admin thread before any member it reaches is torn down; the
    // remaining members then destroy in reverse declaration order.
    if (server_) {
        server_->stop();
    }
}

void AdminStack::run()
{
    server_->run();
}

void AdminStack::stop()
{
    server_->stop();
}

std::uint16_t AdminStack::boundPort() const
{
    return server_->boundPort();
}

PersistentAuditSink& AdminStack::auditSink()
{
    return *_audit_sink;
}

storage::sql::SqlAdminAuditRepository& AdminStack::auditRepository()
{
    return *_audit_repo;
}

AdminAuthService& AdminStack::authService()
{
    return *auth_service_;
}

commands::CommandRegistry& AdminStack::registry()
{
    return *runtime_->registry;
}

}  // namespace admin
}  // namespace url_shortener
