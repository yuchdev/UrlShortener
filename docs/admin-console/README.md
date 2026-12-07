# Admin Console

The admin console is a session-authenticated browser UI for managing short
links, viewing analytics, exploring visitor/fingerprint/IP identity data,
managing console users, and reviewing audit logs. It is served by a **dedicated
loopback-only HTTP listener** (`AdminHttpServer`) that is **off by default** and
completely separate from the public `0.0.0.0` shortener listener.

For design rationale and interface contracts see
[ADR 0004](../adr/0004-admin-console-reconciliation.md) and
[plan.md](../roadmap/0002-admin_console/plan.md).

## Contents

- [README.md](README.md) — this file; setup and first-admin creation
- [admin-api.md](admin-api.md) — every `/admin/api/v1/*` route and its command
- [react-architecture.md](react-architecture.md) — frontend layout and stack
- [fingerprinting.md](fingerprinting.md) — provider config, tracking endpoints, risk scoring
- [security-and-privacy.md](security-and-privacy.md) — session, CSRF, roles, audit, masking
- [local-development.md](local-development.md) — running the dev servers locally
- [testing.md](testing.md) — test strategy and how to run each suite
- [screens.md](screens.md) — annotated tour of each console page

## Prerequisites

- The server binary `cmake-build/url_shortener` must be built.
- A non-default analytics hash salt is required:
  `URL_SHORTENER_ANALYTICS_HASH_SALT` must be set to a private value. An unset
  or empty variable leaves the built-in default (`dev-analytics-salt`), and the
  server refuses to start in admin mode with that default.
- `--admin-data-dir` must be given (there is no working-directory default) and
  must be creatable and writable. The directory is created if it does not
  exist and its mode is tightened to `0700`; `admin_auth.db` inside it is
  created with mode `0600`.
- Node.js 22 or newer and npm are required to build or develop the frontend
  (`engines.node` is `>=22` in both `web/admin` and `web/tracker`).

## Starting the server with the admin listener

```bash
export URL_SHORTENER_ANALYTICS_HASH_SALT=<your-random-salt>

./cmake-build/url_shortener \
  --admin-enabled true \
  --admin-port 9000 \
  --admin-bind-address 127.0.0.1 \
  --admin-data-dir /var/lib/url-shortener/admin \
  --admin-assets-dir web/admin/dist
```

**The admin listener binds loopback only.** Passing any non-loopback value for
`--admin-bind-address` is refused at startup. Plain HTTP is used on the
loopback interface; TLS on the admin listener is not implemented
(`--admin-tls-enabled true` is refused at startup).

The command above also starts the public shortener listener on its defaults
(`0.0.0.0`, port `8000`); restrict it with `--http-bind-address` and
`--http-port` if needed. `--admin-assets-dir` defaults to the **relative** path
`web/admin/dist`, resolved against the server's working directory: pass an
absolute path unless the server is started from the repository root. When the
directory holds no build, `/admin` answers `404` while the API still works.

### Key admin flags

| Flag | Default | Meaning |
|---|---|---|
| `--admin-enabled` | `false` | Enable the admin listener. Off by default. |
| `--admin-bind-address` | `127.0.0.1` | Bind address. Must be a loopback literal. |
| `--admin-port` | `9000` | TCP port for the admin listener. |
| `--admin-assets-dir` | `web/admin/dist` | Built SPA root (served under `/admin`). |
| `--admin-data-dir` | _(required)_ | Directory for `admin_auth.db` (auth + audit + identity). |
| `--admin-tls-enabled` | `false` | Reserved, not implemented; `true` is refused at startup. |
| `--admin-session-idle-seconds` | `1800` | Idle timeout before a session is treated as unauthenticated. |
| `--admin-session-absolute-seconds` | `28800` | Hard session lifetime. |
| `--admin-login-rate-limit` | `10` | Max login attempts per window, counted per (peer, username) and, independently, per peer. `0` disables. |
| `--admin-login-rate-window-seconds` | `60` | Login throttle window. |
| `--admin-list-rate-limit` | `120` | Max read-route requests per session per window. `0` disables. |
| `--admin-list-rate-window-seconds` | `60` | Read-route throttle window. |
| `--admin-mutation-rate-limit` | `30` | Max mutation requests (PATCH/POST, export submits included) per session per window. `0` disables. |
| `--admin-mutation-rate-window-seconds` | `60` | Mutation throttle window. |
| `--admin-identity-rate-limit` | `30` | Max identity explorer requests per session per window. `0` disables. |
| `--admin-identity-rate-window-seconds` | `60` | Identity throttle/audit-dedup window. |
| `--admin-audit-retention-days` | `365` | Days before audit rows are deleted. Floor: 30 (a smaller value is refused at startup). |
| `--admin-identity-retention-days` | `90` | Days before tracking event rows are deleted. Floor: 7 (a smaller value is refused at startup). |

Every `*-window-seconds` value must be greater than 0.

The CSRF key is read from `URL_SHORTENER_ADMIN_CSRF_KEY` (at least 32 bytes; a
shorter value is refused at startup). If unset, a random key is generated at
startup; CSRF tokens issued before a restart then no longer verify, so the
console has to fetch a fresh token from `auth/me` (in practice: reload or sign
in again). The key is a secret and is never logged.

## Creating the first admin user

The first admin account is created with a one-shot CLI subcommand. No HTTP
listener is started; the command writes directly to the `admin_auth.db`
specified by `--admin-data-dir`.

```bash
./cmake-build/url_shortener admin-create-first-admin \
  --username alice \
  --password-stdin \
  --admin-data-dir /var/lib/url-shortener/admin
```

The password is read from stdin (never from an argument or environment
variable). The command fails with an error if an active admin already exists.
Subsequent accounts are created through the console's **Console Users** page or
via `user.create` over the admin transport.

Output of `url_shortener admin-create-first-admin --help`:

```
Usage: url_shortener admin-create-first-admin --username <u> --password-stdin [--admin-data-dir <dir>]

Creates the first admin user (local one-shot; never over HTTP).
The password is read from stdin only (never argv), with echo disabled on a TTY.
Fails if an active admin already exists. --admin-data-dir selects the admin auth store
(the same store the server resolves from --admin-data-dir).
```

Although the usage line brackets `--admin-data-dir`, the store has no default
location, so pass it. Any other option is rejected.

## Building and serving the frontend

Build the React SPA once and point the server at the output:

```bash
cd web/admin
npm install
npm run build          # outputs to web/admin/dist
```

The server serves the directory named by `--admin-assets-dir` as a static SPA
under `/admin`. The login page is served unauthenticated; all
`/admin/api/v1/*` routes except `POST /admin/api/v1/auth/login` require a
valid session cookie.

For the local development workflow, see
[local-development.md](local-development.md).

## Logging in

Navigate to `http://127.0.0.1:9000/admin` in a browser. Enter the username and
password you created with `admin-create-first-admin`. On success the browser
receives an `admin_session` cookie (`HttpOnly`, `SameSite=Strict`,
`Path=/admin`) and the page loads the dashboard (`/admin/dashboard`). Use one
of the hosts the listener accepts (`127.0.0.1`, `localhost` or `[::1]`, with
the admin port); a request with any other `Host` header is refused.

The login response body includes a `csrf_token` that the client stores in
memory and sends as `X-CSRF-Token` on every mutating request.

## Security notes

- **Never expose the admin port to the network.** The admin listener is
  designed to be accessed over an SSH tunnel or on the same host only.
- Tracking (`--fingerprint-tracking-enabled`) requires `--admin-enabled`. If
  `--fingerprint-tracking-enabled` is set without `--admin-enabled`, tracking
  is forced off, a `tracking_forced_off` warning is logged at startup, and the
  public server still starts.
- See [security-and-privacy.md](security-and-privacy.md) for the full session,
  CSRF, role, audit, and masking reference.
