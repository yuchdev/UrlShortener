# Architecture

> **Architecture Decision Records:**
>
> | ADR | Title | Status |
> |-----------------|----------------------------------------------------------------------|----------------------------|
> | [ADR 0001](docs/adr/0001-cli-rest-shared-command-layer.md) | CLI/REST Shared Command Layer | Accepted (amended by 0002) |
> | [ADR 0002](docs/adr/0002-unified-command-model.md) | Unified Command Model (JSON commands and jobs, pluggable transports) | Implemented |
> | [ADR 0003](docs/adr/0003-tui-framework-and-architecture.md) | TUI Framework and Architecture | Implemented |
>
> Earlier references to ADRs on system architecture, backend topology, performance contract,
> security model and SOCI persistence pointed at files that were never committed; their
> content lives in `docs/backend-selection.md`, `docs/storage/`, `docs/configuration.md`, and `docs/security/`.

This document describes the project structure and modular runtime architecture of the
low-latency URL shortener.

## 1) High-level architecture

The service is a single-process asynchronous network server built with a modular design:

- **Transport/runtime**: Boost.Asio + Boost.Beast.
- **Security**: OpenSSL-backed TLS context for HTTPS.
- **Core**: Domain types (`Link`, `ClickEvent`) and utilities in `include/url_shortener/core/`.
- **HTTP**: Server, session handling, and request processing in `include/url_shortener/http/`.
- **Storage**: Pluggable adapters (`IMetadataRepository`, `ICacheStore`, `IRateLimiter`,
  `IClickEventRepository`) under `include/url_shortener/storage/`; wired at startup by
  `composition::InitLinkBackend` into an `ILinkStore` shared by every mode.
- **Analytics**: Asynchronous event queue in `include/url_shortener/analytics/`.
- **Command model**: Unified JSON command registry and job runner in
  `include/url_shortener/commands/`; REST, CLI, stdio, and TUI are transports over it
  (ADR 0002). See [`docs/commands/README.md`](docs/commands/README.md).
- **Terminal UI**: Optional FTXUI-backed interactive client in `src/tui/` (ADR 0003,
  built when `URLSHORTENER_ENABLE_TUI=ON`).

Data flow:

1. `main.cpp` parses CLI flags into `ServerConfig`.
2. `composition::InitLinkBackend` selects the storage backend and installs it as the
   process-wide `app::LinkBackend::store()`.
3. `HttpServer` is constructed and starts HTTP/HTTPS accept loops.
4. For each connection, `PlainSession` or `TlsSession` handles requests asynchronously;
   `handleShortenerRequest()` delegates to the application `Router`.
5. `RouterBuilder` registers handlers in priority order: observability →
   canonical `/api/v1/links` → compatibility `/api/v1/short-urls` → redirects →
   generic URI-store fallback. Resource and generic command routes call
   `CommandRegistry::execute`; redirect routes call `ILinkStore` directly (fast path).
6. CLI (`link`, `cmd`), `serve-stdio`, and `tui` are other entry points that share
   the same `CommandRegistry` built by `composition::build_command_runtime`
   (ADR 0002 - one registry, no mode builds its own).
7. Analytics events are enqueued to `BoundedClickEventQueue` for background processing.

## 2) Source layout

```text
.
├── include/url_shortener/
│   ├── core/              # domain types, config, utils, clock
│   ├── http/              # server, sessions, Router, RouteRegistry, handlers/
│   ├── app/               # ILinkStore, LinkBackend, LinkCommandService, table sources
│   ├── storage/           # IMetadataRepository, ICacheStore, IRateLimiter,
│   │                      # IClickEventRepository; inmemory/, sql/, sqlite/,
│   │                      # postgres/, redis/ adapters
│   ├── analytics/         # BoundedClickEventQueue, AnalyticsWorker
│   ├── commands/          # envelope, arg_spec, command_registry, job_runner,
│   │                      # transport_adapter, link_commands, browse_commands,
│   │                      # pair_commands, json_scan, catalog
│   ├── transport/         # stdio_adapter
│   ├── tui/               # command_client, in_process_client, screens/
│   ├── composition/       # command_runtime, link_backend_bootstrap, storage_factory
│   ├── cli/               # cli_parser, serve_stdio_dispatch
│   ├── admin/             # AdminRouter, AdminRouteRegistry, session, CSRF,
│   │                      # admin commands/routes/services, masking, export
│   │                      # (AdminHttpServer itself is http/admin_http_server.hpp)
│   ├── fingerprint/       # IFingerprintProvider, normalizer, suspicion analyzer
│   ├── tracking/          # BoundedTrackingQueue, TrackingIngestWorker
│   ├── security/          # AccessGuard, ControlSet
│   ├── observability/     # storage_observability (redactSecretValue)
│   └── config/            # storage_config, server_config types
├── src/
│   ├── core/              # utils.cpp
│   ├── http/              # server, sessions, request_handlers, handlers/,
│   │                      # admin_http_server (the admin acceptor)
│   ├── admin/             # admin router, session/CSRF, routes, commands, services,
│   │                      # masking, export
│   ├── fingerprint/       # provider implementations, normalizer, suspicion analyzer
│   ├── tracking/          # tracking handlers, bounded queue, ingest service/worker
│   ├── app/               # link_backend, link_command_service, repository_link_store, table sources
│   ├── storage/           # adapter implementations (incl. admin identity/audit repos)
│   ├── analytics/         # analytics_worker, bounded_click_event_queue, analytics_service
│   ├── commands/          # all command implementations, json_scan, ndjson session
│   ├── transport/         # stdio_adapter.cpp
│   ├── tui/               # app, screens/, models, field_parsers, theme
│   ├── composition/       # command_runtime, link_backend_bootstrap, storage_factory
│   ├── cli/               # arg_coercion, cmd_dispatch, link_command_dispatch
│   ├── security/          # access_guard.cpp, control_set.cpp
│   ├── observability/     # storage_observability.cpp
│   ├── config/            # storage_config.cpp
│   └── main.cpp
├── web/
│   ├── admin/             # React SPA (TypeScript, Vite, TanStack, ECharts, Tailwind)
│   └── tracker/           # Public tracker bundle (ThumbmarkJS; built, not deployed)
├── tests/
│   ├── unit/              # commands/, admin/, fingerprint/, tui/, http/, ...
│   ├── contract/          # metadata/, admin/ (IMetadataRepository + admin repo suites)
│   ├── integration/       # sqlite/, psql/, redis/, analytics/, admin/, tracking/
│   ├── conformance/       # commands/*.json corpus, runners/, py/ harness
│   ├── fixtures/          # fingerprints/ (fingerprint payload and Pro verification fixtures)
│   ├── perf/              # analytics/, redirect/
│   └── e2e/               # scripts/ (POSIX-only shell tests)
└── docs/
    ├── adr/               # ADR 0001-0004
    ├── admin-console/     # Admin console operator/contributor reference
    ├── api/               # generated HTTP API reference (public listener only)
    ├── commands/          # command catalog, adding-a-transport.md
    ├── cli/               # CLI reference
    ├── tui/               # TUI user guide and development guide
    └── storage/           # backend guides
```

## 3) Runtime components

### 3.1 Entrypoint and lifecycle (`src/main.cpp`)

Responsibilities: parse CLI options into `ServerConfig`; call
`composition::InitLinkBackend` to select and install the storage backend; initialize
`boost::asio::io_context`; manage process signals (`SIGINT`, `SIGTERM`, `SIGHUP`).

### 3.2 Server and sessions (`src/http/`, `src/admin/http/`)

`HttpServer` manages the public listeners and spawns `PlainSession` or `TlsSession`
objects for the asynchronous read/write loop per connection. The public listener
bind address is `0.0.0.0` by default; `--http-bind-address` overrides it. Because
the command API grants Admin to loopback peers, deployments must protect the port with the firewall.

`AdminHttpServer` (`src/http/admin_http_server.cpp`; its router, session middleware
and endpoints live in `src/admin/http/`) is a **separate, optional acceptor** with
its own `io_context` and thread, bound to loopback (`127.0.0.1`, port `9000`) by
default and enabled with `--admin-enabled true`. It serves the admin SPA (static,
no session) and the `/admin/api/v1/*` routes behind session + CSRF authentication;
it is never reachable on the public listener. Non-loopback admin bind values are refused at
startup. Admin TLS is not implemented. See
[`docs/admin-console/README.md`](docs/admin-console/README.md) for setup and
[`docs/admin-console/security-and-privacy.md`](docs/admin-console/security-and-privacy.md)
for the security model.

#### 3.2.1 Admin listener ownership

The admin listener's object graph is lifetime-safe by construction. Two mechanisms
work together. Neither relies on the order of locals in `main.cpp` or in test fixtures.

**1. One owner: `admin::AdminStack`** (`include/url_shortener/admin/core/admin_stack.hpp`).
`main` holds a single `std::unique_ptr<admin::AdminStack>`, created by
`AdminStack::create(config, backend, admin_store)` and started with `run()`. The
class can't be copied or moved, and its constructor is private. It declares its
members in dependency order, so destruction runs from the listener down to the store:

```
AdminAuthStore (shared with main's tracking pipeline)
  └─ SqlAdminAuditRepository ─ PersistentAuditSink (shared_ptr)
  └─ UserCredentials / AuthSession / AuthAuditLog repositories
  └─ PasswordHasher, TokenGenerator ─ AuthBrokerService
  └─ IClock (shared_ptr) ─ login IRateLimiter
  └─ admin-analytics / visitor / fingerprint / ip repositories
  └─ UserManagementService
  └─ composition::CommandRuntime (shared_ptr)
  └─ admin::AdminAuthService (shared_ptr)
  └─ AdminHttpServer ─ AdminRouter        <- declared last, destroyed first
```

`~AdminStack` calls `AdminHttpServer::stop()` first. This joins the admin thread
before any member it touches is destroyed. The order is written down in exactly
one small class. Nothing outside it can reorder, reset, or keep a single member alive.

**2. Shared ownership in the HTTP layer.** `AdminSessionMiddleware`,
`AdminAuthEndpoints`, and `AdminCommandEndpoints` (and so `AdminRouter`) hold
their collaborators by `std::shared_ptr` instead of by reference:

| Component | Co-owns |
|---|---|
| `AdminSessionMiddleware` | `AdminAuthService`, `const IClock`, optional `PersistentAuditSink` |
| `AdminAuthEndpoints` | `AdminAuthService`, `CommandRegistry` |
| `AdminCommandEndpoints` | `CommandRegistry`, `const IClock`, optional `PersistentAuditSink` |
| `AdminAuthService` | optional `PersistentAuditSink` |

- Every constructor, and `AdminRouterBuilder::buildAdminRouter`, throws
  `std::invalid_argument` on a null required handle. A wiring mistake therefore
  fails at startup, not later as a use-after-free.
- The registry handle comes from `composition::shareRegistry(runtime)`. This is an
  aliasing `shared_ptr` that points at the registry but owns the **whole**
  `CommandRuntime`. The registry's handlers borrow the runtime's other members
  (link service, lister, table catalog, analytics service), so keeping only the
  registry alive would not be enough.
- The default clock is `admin::defaultAdminClockPtr()`, a non-deleting handle over
  the program-lifetime static `SystemClock`. Tests inject
  `std::make_shared<ManualClock>(...)`.
- `AdminRouter` is **move-only**: copying is deleted, and it moves into
  `AdminHttpServer`. A router can't be duplicated by accident.

**What stays borrowed, and why that is safe.** `AdminAuthService` still takes
`AuthBrokerService&` and the login `IRateLimiter&`, and `CommandRuntime` handlers
take raw pointers to the stack's repositories. Those objects are owned by the
`AdminStack` and declared before their borrowers. The shared handles never leave
the stack, because the router is owned by the server and the server by the stack.
So no outside holder can keep a borrower alive past what it borrows.
`AdminHttpServer` keeps borrowing `const ServerConfig&`, and `AdminStack` borrows
the `ServerConfig` and `app::LinkBackendHandle`. All of these live for the whole process in `main`.

**Rules for changes.**
- Add new admin dependencies as `AdminStack` members, declared before the members
  that use them.
- Give new HTTP-layer collaborators to the router as `std::shared_ptr`, with a
  null check.
- Never hand out `shareRegistry` or service handles to objects outside the stack.
- Retention jobs in `main` borrow `admin_stack->auditRepository()` and
  `auditSink()`. They are declared after `admin_stack`, so they are destroyed first.

Coverage:
- `admin__92_admin_ownership_safety_test`: null rejection, move-only router,
  `shareRegistry` lifetime, a router that keeps serving login and `me` after every
  external handle is released, and no leaked ownership cycle. It also checks
  that the service, middleware, command endpoints and router co-own their audit
  sink and clock (including across a move), and that a null sink turns auditing off.
- `admin__93_admin_auth_endpoints_test`: every `AdminAuthEndpoints` branch
  (login Host/Content-Type gates, malformed or over-long input, 429, fail-closed
  503, bad credentials, success cookie attributes; logout; `me` csrf injection,
  fallback and 500).
- `admin__90_admin_stack_test`: a real store and listener login and `me`
  round-trip, null-store rejection, teardown in every order, injected-clock
  ownership and idle expiry over TCP, deny auditing into the stack's repository,
  bind failure on a busy port, consistent accessors, TCP logout and CSRF refusal,
  login throttling and Host rejection, store/session lifetime across stack
  teardown and rebuild, concurrent authenticated clients, and isolation between
  separate stacks.

### 3.3 Request handling and route metadata

`handleShortenerRequest()` dispatches through the application `Router`. `RouterBuilder`
registers routes in priority order: observability, canonical `/api/v1/links`,
compatibility `/api/v1/short-urls`, redirects, then generic URI-store fallback.

`RouteRegistry` is the C++ source of truth for route inventory, operation IDs,
compatibility aliases, and generated API documentation
([`docs/api/README.md`](docs/api/README.md)).

Redirect handlers for `GET /{slug}` and `GET /r/{slug}` are a protected fast path:
validate slug, fetch link via `app::LinkBackend::store()`, evaluate state,
update stats best-effort, return redirect response. Management-plane logic stays in
the `/api/v1/links` handlers. The redirect path does not depend on the command layer
(enforced by test `commands__80_redirect_isolation_test`).

HTTP status codes are never hardcoded in C++ code, either as numeric literals
(`404`) or as intermediate numeric constants (`k_status_not_found`). Use the
Boost.Beast enumerators (`boost::beast::http::status::not_found`) directly. Where
an interface needs a number, such as `makeResponse`, error tables, or analytics
events, convert at the point of use with `url_shortener::toUnsigned(status)` or
`url_shortener::toInt(status)` from `include/url_shortener/core/http_status.hpp`. For status-class checks, use
`boost::beast::http::to_status_class` instead of numeric ranges.

### 3.4 Storage and analytics

`composition::InitLinkBackend` selects the storage backend from `StorageConfig` at
startup and installs it as the process-wide `app::LinkBackend::store()`. All modes
- redirects, REST handlers, CLI, and TUI - read and write the same backend through
this single `ILinkStore`. Analytics events are offloaded to `BoundedClickEventQueue`
to preserve redirect latency; `AnalyticsWorker` drains the queue in the background.

### 3.5 Command model and transports

Every link-management operation is a JSON command defined once in
`include/url_shortener/commands/` and executed by `CommandRegistry::execute`.
The pipeline is: validate envelope → authorize (`AccessGuard`) → `ArgSpec` check →
handler → `app::LinkCommandService`. Transports (REST, CLI `cmd`, stdio, TUI, admin)
only differ in how the JSON envelope moves in and out; they contain no per-command logic.

The normative command catalog is [`docs/commands/README.md`](docs/commands/README.md)
(ADR 0002); `docs/commands/adding-a-transport.md` describes `ITransportAdapter`.

The command API (`POST /api/v1/commands`) is off by default and enabled with
`--command-api-enabled`. The `db.*` commands expose exactly three browsable tables:
`links`, `click_events`, and `jobs`.

The admin transport (`AdminHttpServer`) executes commands through its **own**
`CommandRegistry` instance, built by the same composition root
(`composition::build_command_runtime`, with `CommandRuntimeOptions::admin` set) and
only when `--admin-enabled true` is given. That registry holds the shared commands
plus the admin commands (`auth.me`, `analytics.*`, `visitor.*`, `fingerprint.*`,
`ip.*`, `user.*`, `audit.list`, `export.*`). The admin commands are never
registered in the public or local runtimes, so they are unreachable from the public
API and local modes. `user.*` and `audit.list` require `manage_users` permission
(Admin-only). See
[`docs/admin-console/admin-api.md`](docs/admin-console/admin-api.md).

### 3.6 Jobs

Long-running operations (`link.import`, `link.export`) are dispatched asynchronously
via the process-wide `JobRunner` (a bounded thread-pool, in-memory state, one
instance per process). The `job.*` commands query and cancel jobs. A command
response with `"status": "accepted"` carries a job ID; the caller polls `job.get`
or `GET /api/v1/jobs/{id}`.

### 3.7 Terminal UI

The optional FTXUI terminal UI (`src/tui/`, built when
`-DURLSHORTENER_ENABLE_TUI=ON`) provides an interactive client over the shared
`CommandRegistry` through the `ICommandClient` seam. No business logic lives in
TUI code; no service or repository headers are included under `src/tui/`. No HTTP
server is started and no socket is bound in TUI mode. See
[`docs/tui/README.md`](docs/tui/README.md) (user and development guide) and ADR 0003
([docs/adr/0003-tui-framework-and-architecture.md](docs/adr/0003-tui-framework-and-architecture.md)).
The `--read-only` flag downgrades the TUI session to `ControlSet::User`.

## 4) Build/test system

- CMake-based build with `sources.cmake` managing the modular file list.
  TUI sources are inside a `URLSHORTENER_ENABLE_TUI`-guarded block; `commands/`
  and `transport/` sources are always compiled.
- `-DURLSHORTENER_ENABLE_TUI=ON|OFF` (default `ON`); FTXUI is fetched via
  `FetchContent` - no manual installation needed.
- CTest labels: `unit`, `contract`, `integration`, `e2e` (POSIX-only, toggle with
  `-DURLSHORTENER_ENABLE_E2E_TESTS=OFF`), `perf`, and `conformance` (cross-transport
  corpus under `tests/conformance/`).
- Drift tests: `commands__12_catalog_drift` (command catalog block 3.7),
  `docs__05_api_reference_matches_registry` (API reference).
- See [`docs/testing/README.md`](docs/testing/README.md) for the full test-plan index.
