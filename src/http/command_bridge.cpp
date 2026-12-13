#include <chrono>
#include <memory>
#include <string>
#include <utility>

#include <url_shortener/app/link_backend.hpp>
#include <url_shortener/commands/link_command_codec.hpp>
#include <url_shortener/composition/command_runtime.hpp>
#include <url_shortener/composition/link_backend_bootstrap.hpp>
#include <url_shortener/core/config.hpp>
#include <url_shortener/core/http_status.hpp>
#include <url_shortener/http/command_bridge.hpp>
#include <url_shortener/http/request_handlers.hpp>
#include <url_shortener/http/tracking_throttle.hpp>
#include <url_shortener/storage/errors/rate_limit_error.hpp>
#include <url_shortener/storage/i_rate_limiter.hpp>
#include <url_shortener/storage/models/rate_limit_decision.hpp>

namespace url_shortener
{
namespace http
{

commands::CallerContext resource_route_caller()
{
    commands::CallerContext caller;
    // Fixed, non-identifying labels: never a peer IP, token, or request value
    // (threat model T-84). The Admin role preserves today's open resource
    // routes exactly (threat model T-60); Milestone 0002 replaces it.
    caller.principal = "rest-resource";
    caller.control_set = ControlSet::Admin;
    caller.transport = "rest";
    return caller;
}

namespace
{

/**
 * @brief The fallback command runtime used when no process-wide runtime was
 * installed (unit tests and tools that never call `main`'s startup wiring).
 *
 * Built exactly once, lazily, over the legacy process-wide holders (an inactive
 * @ref app::LinkBackendHandle, so `build_command_runtime` selects the
 * `LegacyLinkLister` over the global `linkRepository()` and binds the link
 * service to `app::LinkBackend::store()`), using a fixed default `ServerConfig`
 * that lives for the whole process. The function-local statics make the
 * one-time build thread-safe (C++11 static init) and never per request; the
 * `ServerConfig` static is declared before the runtime static so it is
 * destroyed after it, satisfying the service's "config outlives the runtime"
 * contract.
 * @return The single shared fallback runtime; never null.
 */
std::shared_ptr<composition::CommandRuntime> default_request_runtime()
{
    static const ::ServerConfig s_default_config;
    static const std::shared_ptr<composition::CommandRuntime> s_runtime =
        std::make_shared<composition::CommandRuntime>(
            composition::build_command_runtime(s_default_config,
                                               app::LinkBackendHandle {}));
    return s_runtime;
}

}  // namespace

std::shared_ptr<composition::CommandRuntime> request_runtime()
{
    // Prefer the one process-wide runtime main built from the active backend
    // handle (so link.list / db.rows read the same store link CRUD writes to —
    // no split brain under --storage-config). When none is installed, fall back
    // to the lazily-built-once legacy default, never a per-request build.
    if (std::shared_ptr<composition::CommandRuntime> installed =
            composition::process_command_runtime())
    {
        return installed;
    }
    return default_request_runtime();
}

std::shared_ptr<::IRateLimiter> create_rate_limiter()
{
    // The limiter rides on the one shared runtime (process-wide in production,
    // the lazily-built fallback in tests), so the create adapter reaches the
    // same limiter main wired at startup. A null field (the fallback runtime,
    // built from a handle with no limiter) means "throttle not wired" -> the
    // adapter skips it (fail-open). No fail-closed-while-serving special case
    // is needed here: a null limiter only suppresses the throttle, and when the
    // process is serving-without-runtime the create command itself already
    // fails closed in execute_resource_command.
    return request_runtime()->create_rate_limiter;
}

std::optional<BeastResponse> apply_create_throttle(const BeastRequest& req,
                                                   const ::ServerConfig& config,
                                                   const bool is_tls,
                                                   const RouteContext& context)
{
    // Skip when no limiter is wired (the unit-test fallback runtime) or the
    // throttle is disabled (limit 0). Keyed on the TCP peer address only, never
    // a header.
    const auto limiter = create_rate_limiter();
    if (!limiter || config.link_create_rate_limit <= 0) {
        return std::nullopt;
    }

    // Peerless requests (remote_endpoint error, non-socket dispatch) share one
    // fixed fallback bucket ("peer:unknown") rather than bypassing the throttle
    // - fail-closed to a shared bucket so an attacker cannot escape the
    // throttle by suppressing the peer. The "link_create:" prefix namespaces
    // the key so it cannot collide with other IRateLimiter users of a shared
    // Redis backend.
    const std::string throttle_key = "link_create:"
        + (context.peer.has_value() ? context.peer->to_string()
                                    : std::string("peer:unknown"));
    RateLimitError rl_error = RateLimitError::none;
    const RateLimitDecision decision = limiter->Allow(
        throttle_key,
        config.link_create_rate_limit,
        std::chrono::seconds(config.link_create_rate_window_seconds),
        &rl_error);
    if (!decision.allowed && rl_error == RateLimitError::none) {
        // Over limit: peer-free counter only (no log flooding, no PII).
        metricsRegistry().create_throttle_rejected_total.fetch_add(1);
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   toUnsigned(boost::beast::http::status::too_many_requests),
                                                   "rate_limited",
                                                   "Too many requests");
    }
    if (rl_error != RateLimitError::none) {
        // Limiter failure -> fail open (Redis-down convention). Count every
        // occurrence and warn only on the first so a sustained limiter outage
        // is visible without per-request flooding. Never log the peer, the key,
        // or the body (client PII, threat model T-70/T-84).
        if (metricsRegistry().create_throttle_fail_open_total.fetch_add(1) == 0)
        {
            logStructured("WARN",
                          "create throttle fail-open: rate limiter unavailable",
                          {{"component", "url_shortener"}});
        }
    }
    return std::nullopt;
}

std::optional<commands::CommandResponse> rest_policy_refusal(
    const commands::CommandRegistry& registry,
    std::string_view command,
    std::string_view id)
{
    const commands::CommandDescriptor* descriptor = registry.find(command);
    if (descriptor != nullptr
        && descriptor->permission == commands::Permission::manage_users)
    {
        // Transport rule: this transport never carries user management. Refuse
        // for every role/peer, including Admin, before execute (T-61). The
        // fixed message matches execute's own denial message so REST bodies are
        // identical whichever path denies (contract C3), and carries no value.
        return commands::make_failure(
            std::string(id),
            commands::make_error(commands::CommandErrorCode::not_authorized,
                                 "permission denied"));
    }
    return std::nullopt;
}

std::string legacy_error_code(const commands::CommandError& error)
{
    // Promote exactly the two stats details the legacy codeForAppError
    // promotes, and only for invalid_field. Every other invalid_field message
    // (including the amended range_too_large and "slug: missing") keeps the
    // generic invalid_request code (threat model T-62).
    if (error.code == commands::CommandErrorCode::invalid_field
        && (error.message == commands::detail_invalid_timestamp
            || error.message == commands::detail_invalid_bucket))
    {
        return error.message;
    }
    return std::string(commands::error_info_for(error.code).legacy_rest_code);
}

BeastResponse resource_response(const BeastRequest& req,
                                const ::ServerConfig& config,
                                const bool is_tls,
                                const commands::CommandResponse& response,
                                const unsigned success_status)
{
    // A job-carrying response is never produced by a resource route; a resource
    // route has no job-rendering path, so surface it as internal (T-63).
    if (response.ok && response.job.has_value()) {
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   toUnsigned(boost::beast::http::status::internal_server_error),
                                                   "internal_error",
                                                   "internal error");
    }
    if (response.ok) {
        return url_shortener::makeResponse(req,
                                           config,
                                           is_tls,
                                           success_status,
                                           response.result_json,
                                           "application/json");
    }
    // Status and code come from the 01.0/02 legacy columns (which copy
    // statusForAppError/codeForAppError), and the message is the
    // command/service layer's fixed, value-free text, so the envelope is
    // byte-identical to today's (contract C3/C6).
    const commands::error_info& info =
        commands::error_info_for(response.error.code);
    return url_shortener::makeApiErrorResponse(
        req,
        config,
        is_tls,
        info.legacy_rest_status,
        legacy_error_code(response.error),
        response.error.message);
}

commands::CommandResponse execute_resource_command(
    const commands::CommandRegistry& registry,
    std::string_view command,
    std::string args_json,
    std::string request_id,
    const commands::CallerContext& caller)
{
    if (std::optional<commands::CommandResponse> refusal =
            rest_policy_refusal(registry, command, request_id))
    {
        return std::move(*refusal);
    }

    commands::CommandRequest request;
    request.v = 1;
    request.id = std::move(request_id);
    request.command = std::string(command);
    request.args_json = std::move(args_json);
    // options stays default ({}): resource routes never request dry_run/async.
    return registry.execute(caller, request);
}

commands::CommandResponse execute_resource_command(const ::ServerConfig& config,
                                                   std::string_view command,
                                                   std::string args_json,
                                                   std::string request_id)
{
    return execute_resource_command(config,
                                    command,
                                    std::move(args_json),
                                    std::move(request_id),
                                    resource_route_caller());
}

commands::CommandResponse execute_resource_command(
    const ::ServerConfig& config,
    std::string_view command,
    std::string args_json,
    std::string request_id,
    const commands::CallerContext& caller)
{
    // The runtime is process-wide and config-bound at startup (or the legacy
    // default's fixed config), so @p config is no longer read here; it stays in
    // the signature because the REST handlers (subtasks 07/09) hold the request
    // ServerConfig and the response renderers still take it. In production the
    // installed runtime was built from this same config.
    (void)config;
    // Fail closed while serving (security finding 04.0/03): the lazily-built
    // fallback in request_runtime() borrows app::LinkBackend::store() by
    // reference and is only ever valid for non-serving unit tests/tools. If the
    // process has latched "serving" yet no process runtime was installed, that
    // fallback's borrow may dangle, so refuse the command with a value-free
    // `internal` error (rendered as 500 internal_error) instead of executing
    // against it. The fallback is still used for the non-serving case below.
    if (app::LinkBackend::serving()
        && composition::process_command_runtime() == nullptr)
    {
        return commands::make_failure(
            std::move(request_id),
            commands::make_error(commands::CommandErrorCode::internal,
                                 "internal error"));
    }
    const std::shared_ptr<composition::CommandRuntime> runtime =
        request_runtime();
    return execute_resource_command(*runtime->registry,
                                    command,
                                    std::move(args_json),
                                    std::move(request_id),
                                    caller);
}

commands::CommandResponse execute_command_envelope(
    const ::ServerConfig& config,
    const commands::CommandRequest& request,
    const commands::CallerContext& caller)
{
    (void)config;
    // Fail closed while serving (security finding 04.0/03): see the explicit-
    // caller execute_resource_command overload. If the process has latched
    // "serving" yet no process runtime was installed, request_runtime()'s
    // lazily-built fallback may hold a dangling store borrow, so refuse with a
    // value-free `internal` error (rendered as 500) instead of executing.
    if (app::LinkBackend::serving()
        && composition::process_command_runtime() == nullptr)
    {
        return commands::make_failure(
            request.id,
            commands::make_error(commands::CommandErrorCode::internal,
                                 "internal error"));
    }
    const std::shared_ptr<composition::CommandRuntime> runtime =
        request_runtime();
    // Transport policy: refuse manage_users for every role/peer before execute
    // (threat model T-61); the descriptor's handler is never entered.
    if (std::optional<commands::CommandResponse> refusal = rest_policy_refusal(
            *runtime->registry, request.command, request.id))
    {
        return std::move(*refusal);
    }
    // options (dry_run/async) are forwarded verbatim: this is the one execute
    // path that preserves them. Authorization happens inside execute (C7).
    return runtime->registry->execute(caller, request);
}

bool command_api_enabled(const ::ServerConfig& config)
{
    return config.command_api_enabled;
}

ControlSet command_api_control_set(const ::ServerConfig& config)
{
    // Case-sensitive: only the exact token "admin" selects Admin; every other
    // value (including the default "user") is the least-privilege role.
    return config.command_api_role == "admin" ? ControlSet::Admin
                                              : ControlSet::User;
}

bool is_loopback_peer(const boost::asio::ip::address& peer)
{
    if (peer.is_v4()) {
        // 127.0.0.0/8: the whole loopback block, not just 127.0.0.1.
        return (peer.to_v4().to_uint() & 0xFF000000u) == 0x7F000000u;
    }
    if (peer.is_v6()) {
        const boost::asio::ip::address_v6 v6 = peer.to_v6();
        if (v6.is_loopback()) {
            return true;  // ::1
        }
        // IPv4-mapped IPv6 (::ffff:a.b.c.d): bytes 0..9 zero, 10..11 == 0xff,
        // 12..15 the embedded IPv4. Decode by bytes to avoid the deprecated
        // address_v6::is_v4_mapped()/v4_mapped_t API, then re-check 127/8.
        const boost::asio::ip::address_v6::bytes_type b = v6.to_bytes();
        const bool v4_mapped = b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0
            && b[4] == 0 && b[5] == 0 && b[6] == 0 && b[7] == 0 && b[8] == 0
            && b[9] == 0 && b[10] == 0xff && b[11] == 0xff;
        if (v4_mapped) {
            return b[12] == 127;  // embedded 127.0.0.0/8
        }
    }
    return false;
}

commands::CallerContext command_api_caller(
    const ::ServerConfig& config,
    const std::optional<boost::asio::ip::address>& peer)
{
    commands::CallerContext caller;
    // Fixed, non-identifying labels: never a peer IP, token, or request value
    // (threat model T-84).
    caller.principal = "command-api";
    caller.transport = "rest";
    // Fail closed: Admin only when the configured role is admin AND the peer is
    // present and loopback. An absent peer (std::nullopt) is non-loopback, so a
    // request with no resolvable peer always runs as User (threat model
    // T-64/T-70).
    const bool loopback = peer.has_value() && is_loopback_peer(*peer);
    caller.control_set =
        (command_api_control_set(config) == ControlSet::Admin && loopback)
        ? ControlSet::Admin
        : ControlSet::User;
    return caller;
}

std::optional<BeastResponse> apply_tracking_throttle(
    const BeastRequest& req,
    const ::ServerConfig& config,
    const bool is_tls,
    const RouteContext& context)
{
    // Skip when no limiter is wired (the unit-test fallback runtime) or the
    // throttle is disabled (limit 0). Keyed on the TCP peer address only, never
    // a header (D4 / T-210).
    const auto limiter = create_rate_limiter();
    if (!limiter || config.fingerprint.tracking_rate_limit == 0) {
        return std::nullopt;
    }

    // Peerless requests (remote_endpoint error, non-socket dispatch) share one
    // fixed fallback bucket rather than bypassing the throttle - fail-closed to
    // a shared bucket so an attacker cannot escape the throttle by suppressing
    // the peer. The "tracking:" prefix namespaces the key so it cannot collide
    // with other IRateLimiter users of a shared Redis backend.
    const std::string throttle_key = "tracking:"
        + (context.peer.has_value() ? context.peer->to_string()
                                    : std::string("peer:unknown"));
    RateLimitError rl_error = RateLimitError::none;
    const RateLimitDecision decision = limiter->Allow(
        throttle_key,
        config.fingerprint.tracking_rate_limit,
        std::chrono::seconds(config.fingerprint.tracking_rate_window_seconds),
        &rl_error);
    if (!decision.allowed && rl_error == RateLimitError::none) {
        // Over limit: peer-free counter only (no log flooding, no PII). A
        // generic 429 that reflects no request input.
        metricsRegistry().create_throttle_rejected_total.fetch_add(1);
        return url_shortener::makeApiErrorResponse(req,
                                                   config,
                                                   is_tls,
                                                   toUnsigned(boost::beast::http::status::too_many_requests),
                                                   "rate_limited",
                                                   "Too many requests");
    }
    if (rl_error != RateLimitError::none) {
        // Limiter failure -> fail open (Redis-down convention); count it, never
        // log the peer, the key, or the body (client PII, threat model
        // T-70/T-84).
        metricsRegistry().create_throttle_fail_open_total.fetch_add(1);
    }
    return std::nullopt;
}

}  // namespace http
}  // namespace url_shortener
