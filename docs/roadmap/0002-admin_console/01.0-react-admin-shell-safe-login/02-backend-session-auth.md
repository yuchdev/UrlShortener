# 02 - Backend Session Auth (Admin Listener + Transport Auth)

> Amended 2026-12-02 per ADR 0004 (superseded design replaced).

**Parent task:** 01.0 React Admin Shell and Safe Login Integration
**State:** ✅ Complete
**Depends on:** none
**Blocks:** 05, 03

## Objective

Stand up the **dedicated loopback admin listener** and its transport auth
layer: a sibling `AdminHttpServer` + `AdminRouterBuilder`, the session/CSRF
middleware, the SPA static-asset handler, the `auth.login`/`auth.logout`/
`auth.me` surface, and the admin command-runtime seam. This replaces the
superseded `AdminRouter`/`AdminStaticAssetsHandler`/`AdminSessionMiddleware`/
`AdminPermissionMiddleware`/`AdminAuthController`/`AdminUserDto` controller
design, which is **dropped** per
[ADR 0004 §1-2, §4, §8](/docs/adr/0004-admin-console-reconciliation.md): there
are no `src/admin/controllers/*` holding business logic, no permission
middleware (authorization stays in the command registry), and no `AdminUserDto`.

All credential logic stays in the existing `AuthBrokerService` (reused
unchanged, hash-only persistence). This subtask adds the transport that drives
it and the one place sessions become a `commands::CallerContext`.

> **Audit note.** `admin::PersistentAuditSink`, the `admin_audit_log` migration,
> `IAdminAuditRepository`, and the first-admin CLI are built in the sibling
> subtask [05](05-audit-write-foundation-and-first-admin-cli.md). This subtask
> depends on 05 for a non-stub audit sink and a bootstrapped admin, so 05 runs
> immediately after it. Until 05 lands, wire the auth endpoints and middleware
> against the `commands::IAuditSink` seam and the `admin_audit` write interface
> by **interface only** (inject them); do not write a second audit path here.

## Files to add

Public headers under `include/url_shortener/`, sources under `src/`; every
`.cpp` is listed in `sources.cmake` (snake_case, C++17), per
[ADR 0004 §13](/docs/adr/0004-admin-console-reconciliation.md).

```text
include/url_shortener/http/admin_http_server.hpp
src/http/admin_http_server.cpp

include/url_shortener/admin/http/admin_router_builder.hpp
src/admin/http/admin_router_builder.cpp
include/url_shortener/admin/http/admin_route_registry.hpp
src/admin/http/admin_route_registry.cpp
include/url_shortener/admin/http/admin_session_middleware.hpp
src/admin/http/admin_session_middleware.cpp
include/url_shortener/admin/http/admin_csrf.hpp
src/admin/http/admin_csrf.cpp
include/url_shortener/admin/http/admin_static_assets.hpp
src/admin/http/admin_static_assets.cpp
include/url_shortener/admin/http/admin_auth_endpoints.hpp
src/admin/http/admin_auth_endpoints.cpp

include/url_shortener/admin/service/admin_auth_service.hpp
src/admin/service/admin_auth_service.cpp

include/url_shortener/admin/commands/admin_command_registration.hpp
src/admin/commands/admin_command_registration.cpp
```

## Files to modify

```text
include/url_shortener/core/config.hpp         # add ServerConfig::admin (AdminConfig) block
src/cli_parser.cpp                            # parse --admin-* flags + URL_SHORTENER_ADMIN_CSRF_KEY
src/main.cpp                                  # construct AdminHttpServer in server mode iff --admin-enabled
include/url_shortener/composition/command_runtime.hpp   # add CommandRuntimeOptions::admin
src/composition/command_runtime.cpp           # register admin descriptors when options.admin present
sources.cmake                                 # list every new .cpp; add ADMIN_UNIT_SOURCES / ADMIN_INTEGRATION_SOURCES
```

## Configuration (`ServerConfig::admin`, ADR 0004 §1)

Add an `AdminConfig` struct under `ServerConfig::admin`, parsed in
`src/cli_parser.cpp`. There is no general app YAML; these are CLI flags / env.

| Flag / env | Default | Field |
|---|---|---|
| `--admin-enabled` | `false` | `admin.enabled` |
| `--admin-bind-address` | `127.0.0.1` | `admin.bind_address` |
| `--admin-port` | `9000` | `admin.port` |
| `--admin-assets-dir` | `web/admin/dist` | `admin.assets_dir` |
| `--admin-session-idle-seconds` | `1800` | `admin.session_idle_seconds` |
| `--admin-session-absolute-seconds` | `28800` | `admin.session_absolute_seconds` |
| `--admin-login-rate-limit` | `10` | `admin.login_rate_limit` |
| `--admin-login-rate-window-seconds` | `60` | `admin.login_rate_window_seconds` |
| `URL_SHORTENER_ADMIN_CSRF_KEY` (env) | random per start | `admin.csrf_key` (secret; never logged) |

A non-loopback `--admin-bind-address` requires an explicit, logged
acknowledgement and is discouraged (the auth broker is local-only). The admin
TLS settings reuse the existing `TlsConfig` shape under `admin.tls` when the
operator fronts the admin port with TLS; the default is plain HTTP on loopback.
`admin.csrf_key` must never appear in logs or in `system.info`.

## New types and functions

### `AdminHttpServer` (own loopback acceptor on the shared `io_context`)

A sibling of `HttpServer`. Constructed only in server mode, at the same point in
`main.cpp` where `HttpServer` is built (after every one-shot short-circuit), and
only when `admin.enabled` - so `cmd`/`tui`/`serve-stdio` bind nothing (contract
C5). Owns a loopback acceptor on the process's shared `boost::asio::io_context`,
spawns one session per connection (plain or TLS per `admin.tls`), and dispatches
each request to the admin `Router` returned by `AdminRouterBuilder`. Holds
`ServerConfig` by reference (process lifetime), like `HttpServer`.

```cpp
/// Borrows io_context, ServerConfig, and the command runtime provider for the
/// process lifetime; none is copied. See admin_http_server.hpp for the full
/// Doxygen contract (lifetimes, thread-safety, SIGHUP TLS reload parity).
AdminHttpServer(boost::asio::io_context& io,
                const ServerConfig& config,
                admin::AdminRouter router);
```

### `admin::AdminRouterBuilder::buildAdminRouter(...)`

Registers admin routes **first-match wins** into a dedicated
`admin::AdminRouteRegistry` (mirrors `RouteRegistry`; **not** added to the
public `RouteRegistry` that drives `docs/api/README.md`):

```text
/admin/api/v1/auth/*        -> admin_auth_endpoints (transport auth)
/admin/api/v1/*             -> admin command adapters (later tasks; 404 terminal here in 01.0)
/admin  +  /admin/assets/*  -> admin_static_assets (SPA)
*                           -> 404 not_found terminal (never the URI store)
```

Because `AdminHttpServer` is a **separate acceptor with its own router**,
`/admin/...` can never fall into the public router's generic `/{path}`
URI-store fallback.

### `admin::AdminSessionMiddleware`

Wraps every `/admin/api/v1/*` handler except `POST /admin/api/v1/auth/login` and
the static assets. Per request:

1. Read the `admin_session` cookie; `revokeToken`-less `introspectToken(raw)`
   against `AuthBrokerService`. Missing/invalid/expired -> `401 not_authenticated`.
2. Idle check: `now - session.lastUsedAt > admin.session_idle_seconds` ->
   `401 not_authenticated` (absolute expiry is already enforced by the broker
   via `sessionLifetime = admin.session_absolute_seconds`).
3. On a mutating method (`POST`,`PATCH`,`PUT`,`DELETE`) validate `X-CSRF-Token`
   via `admin_csrf` (constant-time compare of the recomputed HMAC); miss ->
   `403 csrf_failed`. (`POST /auth/login` is exempt.)
4. Build `commands::CallerContext{ principal = user.username,
   control_set = user.controlSet, transport = "admin" }` and hand off. The
   `control_set` is the **sole** authorization input the registry reads
   (contract C7); there is **no** permission middleware here.

On a `401`/`403` short-circuit it writes a `permission_denied` /
`not_authenticated` audit row (via the injected admin-audit interface; see
subtask 05) with a populated `source_ip_hash` (HMAC of the peer, never raw) and
`request_id`, and renders the error via `makeApiErrorResponse`.

### `admin::admin_csrf`

Free functions (no state beyond the key): `deriveCsrfToken(key, session_id) ->
hex(HMAC-SHA256(key, session_id))` and `verifyCsrfToken(key, session_id,
presented)` (constant-time). No `auth_sessions` schema change (the token is
recomputed per request).

### `admin::AdminStaticAssetsHandler` (serving `admin.assets_dir`)

`GET`/`HEAD` only. Percent-decode the sub-path; reject a `..` segment, a NUL, a
backslash, or a leading `/` after joining; canonicalise and confine
component-wise to the assets root (a resolved path outside the root, including
via a symlink, is `404`); never serve dotfiles. History fallback: a non-asset,
non-API `GET` returns `index.html`. Cache headers: fingerprinted bundles under
`/admin/assets/*` get `Cache-Control: public, max-age=31536000, immutable`;
`index.html` and the SPA fallback get `Cache-Control: no-cache`. Static assets
require **no** session (the login page must load unauthenticated).

### `admin::AdminAuthService` (over `AuthBrokerService`)

The thin service the auth endpoints call; adds **no** credential logic.

```cpp
/// Throttled login. Returns a freshly minted raw session token and the
/// user's role on success; an indistinguishable failure otherwise.
/// The raw token is handed straight to the Set-Cookie writer and NEVER enters
/// a CommandRequest/CommandResult/AuditRecord/log (ADR 0004 §2 secrets rule).
LoginOutcome login(peer, username, password);   // wraps verifyPassword + createSession
void         logout(rawToken);                   // wraps revokeToken
SessionView  introspect(rawToken);               // wraps introspectToken
```

Login throttling uses a dedicated `IRateLimiter` keyed
`admin_login:<peer>:<username>` with `admin.login_rate_limit` /
`admin.login_rate_window_seconds` (reuses the rate-limiter port and the
create-throttle pattern). Over-limit -> `429 rate_limited`, no credential check.
Login errors are generic (`verifyPassword` already returns an indistinguishable
failure); the API returns a fixed `401 not_authenticated` with no field detail.

### `admin::AdminAuthEndpoints` (transport auth; not generic commands)

| Route | Behaviour | Audit |
|---|---|---|
| `POST /admin/api/v1/auth/login` | Body `{username,password}`. Throttled. On success: `AdminAuthService::login`, set the `admin_session` cookie, return `200 {username, role, permissions[], csrf_token}` (no token in the body). On failure: `401 not_authenticated`. Exempt from the session requirement. | `login.success`/`login.failure` with `source_ip_hash` |
| `POST /admin/api/v1/auth/logout` | Read the cookie, `AdminAuthService::logout`, clear the cookie, `204`. CSRF required. | `logout` |
| `GET  /admin/api/v1/auth/me` | Execute the `auth.me` command as the session caller; augment the result with the derived `csrf_token`. `200 {username, role, permissions[], csrf_token}`. | none (read) |

Cookie `admin_session`: value is the raw 64-hex `AuthBrokerService` token
(persisted only as its SHA-256 hash by the broker); attributes `HttpOnly`,
`SameSite=Strict`, `Path=/admin`, `Max-Age = admin.session_absolute_seconds`,
and `Secure` **iff** the admin connection is TLS (omitted on the default
plain-HTTP loopback listener, otherwise the browser never sends it to
`http://127.0.0.1` and login is impossible).

`auth.login`/`auth.logout` are **not** registry commands (they carry the raw
token secret; ADR 0004 §4, §6). `auth.me` **is** a registry command (it carries
no secret).

### `auth.me` command + admin command-runtime seam

`admin::registerAdminCommands(registry, services)` is the one place admin
descriptors enter the registry. In this subtask it registers only `auth.me`:

| Command | Perm | Kind | Args | Result |
|---|---|---|---|---|
| `auth.me` | `read` | sync | - | `{username, role, permissions[]}` (the transport adds `csrf_token`) |

`permissions[]` is a **derived UI hint** computed from the role via the
documented UI-permission mapping (ADR 0004 §5), not a backend authorization
axis. Later tasks (03.0-08.0) extend `registerAdminCommands` with their
descriptors; keep the function append-only.

The admin registry is obtained from the **one** builder,
`composition::build_command_runtime`, exactly as `serve-stdio`/`tui` do
(contract C11). Add one optional field:

```cpp
struct CommandRuntimeOptions {
    std::shared_ptr<commands::IAuditSink> audit_sink;   // existing
    PairFileOptions                       file_paths;   // existing
    std::optional<AdminRuntimeServices>   admin;        // NEW (ADR 0004 §1)
};
```

`AdminRuntimeServices` bundles the admin service/repository dependencies and the
`AuthBrokerService`. When `options.admin` is present, the builder additionally
calls `admin::registerAdminCommands` into the same registry and installs the
admin audit sink (subtask 05). The public REST/CLI/TUI/stdio runtimes pass
**no** admin options, so their registries never contain admin commands at all -
the only surface that exposes them is the admin listener. The public command
bridge keeps its `rest_policy_refusal` of `manage_users` (`src/http/command_bridge.cpp`)
unchanged (ADR 0004 §3).

## Constraints

- No `src/admin/controllers/*` holding business logic, no `AdminUserDto`, no
  permission middleware: authorization is `AccessGuard` inside
  `CommandRegistry::execute` on the session-derived `ControlSet` (ADR 0004 §1-2,
  §5).
- The raw session token and the submitted password never enter a
  `CommandRequest`, `CommandResult`, `AuditRecord`, or any log (ADR 0004 §2).
  The admin transport must not enable request-body logging.
- Error bodies use `url_shortener::makeApiErrorResponse` and the as-built
  command error-code -> HTTP table, **plus** the two transport-only codes
  `not_authenticated` (`401`) and `csrf_failed` (`403`) (ADR 0004 §7; plan.md
  C4). Handlers never switch on error codes.
- `admin.csrf_key` and any TLS private key are never logged (CLAUDE.md,
  `observability::redactSecretValue`).

## Tests (registered in `ADMIN_UNIT_SOURCES` / `ADMIN_INTEGRATION_SOURCES`,
prefix `admin__`)

Full test authoring is subtask [04](04-tests-and-e2e.md); this subtask must
leave these targets buildable:

- `tests/unit/admin/01_admin_csrf_test.cpp` -> `admin__01_admin_csrf_test`
  (derive/verify, constant-time, wrong-key reject).
- `tests/unit/admin/02_admin_session_middleware_test.cpp` ->
  `admin__02_admin_session_middleware_test` (authenticated accept; anonymous ->
  `not_authenticated`; expired/idle -> `not_authenticated`; missing/invalid
  `X-CSRF-Token` on a mutating request -> `csrf_failed`; `POST /auth/login`
  exempt).
- `tests/unit/admin/03_admin_static_assets_test.cpp` ->
  `admin__03_admin_static_assets_test` (`..`/symlink/dotfile reject; SPA
  fallback; cache headers).
- `tests/integration/admin/01_admin_auth_api_test.cpp` ->
  `admin__01_admin_auth_api_test` (login success/failure, authenticated vs
  anonymous `auth.me`, logout, loopback-only bind, CSRF required on logout).

## Success criteria

- [ ] `AdminHttpServer` binds only `admin.bind_address` (loopback by default)
      and only when `--admin-enabled`; the public listener serves no `/admin`.
- [ ] `cmd`/`tui`/`serve-stdio` bind no admin socket (C5).
- [ ] Anonymous `/admin/api/v1/*` (except `POST /auth/login`) -> `401
      not_authenticated`; a mutating request without a valid `X-CSRF-Token` ->
      `403 csrf_failed`.
- [ ] `POST /auth/login` sets a correct `admin_session` cookie (`HttpOnly`,
      `SameSite=Strict`, `Path=/admin`, `Secure` only under TLS) and returns
      `{username, role, permissions[], csrf_token}` with no token in the body.
- [ ] `GET /auth/me` runs the `auth.me` command and returns the derived
      `csrf_token`; `POST /auth/logout` revokes and clears the cookie (`204`).
- [ ] The static handler serves `web/admin/dist/` under `/admin`, rejects path
      traversal, and SPA-falls back to `index.html`.
- [ ] `build_command_runtime` registers admin commands **only** when
      `options.admin` is set; public runtimes never contain them.
