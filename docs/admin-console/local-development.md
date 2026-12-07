# Local Development

This guide covers running the admin console against a local backend, working
on `web/admin` and `web/tracker`, seeding data, and selecting a local
fingerprint provider.

## Prerequisites

- The server binary must be built: `cmake --build cmake-build`.
- Node.js 22 or newer (`engines.node` is `>=22`) and npm.
- An arbitrary non-default value for `URL_SHORTENER_ANALYTICS_HASH_SALT`.

## Running the backend

Build the SPA once (see below), then start the server from the repository root
with the admin console enabled and a temporary data directory:

```bash
export URL_SHORTENER_ANALYTICS_HASH_SALT=dev-only-not-a-real-secret

./cmake-build/url_shortener \
  --admin-enabled true \
  --admin-port 9000 \
  --admin-bind-address 127.0.0.1 \
  --admin-data-dir /tmp/admin-dev-data \
  --admin-assets-dir web/admin/dist \
  --http-bind-address 127.0.0.1 \
  --http-port 8080
```

The admin listener is on `http://127.0.0.1:9000`; the public shortener is on
`http://127.0.0.1:8080` (without `--http-bind-address` it binds `0.0.0.0`, and
without `--http-port` it uses port `8000`). The data directory is created if
it is missing.

Create the first admin user (run once; fails if one already exists; the
first-admin password must be 8 to 1024 bytes, while passwords set through the
console must be at least 12):

```bash
echo 'my-dev-password' | ./cmake-build/url_shortener \
  admin-create-first-admin \
  --username admin \
  --password-stdin \
  --admin-data-dir /tmp/admin-dev-data
```

## Working on `web/admin`

The console is always served by the backend's admin listener, from the
directory named by `--admin-assets-dir`:

```bash
cd web/admin
npm install
npm run build      # tsc -b && vite build; outputs to web/admin/dist
```

Open `http://127.0.0.1:9000/admin` and log in with the credentials you
created. Rebuild and reload after a source change; the server reads the files
from disk on each request.

`npm run dev` starts the plain Vite dev server (by default
`http://localhost:5173/admin/`). `vite.config.ts` defines **no proxy** and the
API prefix is the compile-time same-origin constant `/admin/api/v1`
(`src/app/config.ts`), so the dev server has no backend behind it: pages
render, but every API request fails. It is useful for layout work only.
Behaviour against data is exercised by the Vitest suites (MSW mocks) and by
the Playwright suite (real backend).

## Seeding data

The default in-memory link store is per process: links created by a separate
`cmd` or `serve-stdio` process are **not** visible to a running server. To
seed links from the command line, give the server and the seed commands the
same SQLite storage config:

```bash
cat > /tmp/admin-dev-storage.yaml <<'YAML'
metadata:
  backend: sqlite
  sqlite_path: /tmp/admin-dev-links.sqlite3
YAML
```

Add `--storage-config /tmp/admin-dev-storage.yaml` to the server command line
above, then seed through `serve-stdio`:

```bash
printf '{"v":1,"command":"link.create","args":{"target_url":"https://example.com","slug":"ex1"}}\n' \
  | ./cmake-build/url_shortener serve-stdio \
      --storage-config /tmp/admin-dev-storage.yaml
```

Or through `cmd`:

```bash
./cmake-build/url_shortener cmd link.create \
  --json '{"target_url":"https://example.com","slug":"ex2"}' \
  --storage-config /tmp/admin-dev-storage.yaml
```

Without a storage config, create links through the running server's public
REST API instead (`POST /api/v1/links`, see `docs/api/README.md`). Redirect
counts come only from real redirects served by the running server
(`curl http://127.0.0.1:8080/ex1`).

## Selecting a local fingerprint provider

For local development, use `thumbmark` (add the two tracking flags to the
server command line above):

```bash
./cmake-build/url_shortener \
  --admin-enabled true \
  --admin-port 9000 \
  --admin-bind-address 127.0.0.1 \
  --admin-data-dir /tmp/admin-dev-data \
  --http-bind-address 127.0.0.1 \
  --http-port 8080 \
  --fingerprint-tracking-enabled true \
  --fingerprint-provider thumbmark
```

Or leave tracking off (the default: omit `--fingerprint-tracking-enabled`) and
work only with link and analytics data; the identity pages then stay empty and
the tracking-fed figures read "Not collected yet".

The provider flag sets the label used for a tracking payload that names no
provider. `noop` (the default) and `thumbmark` need no API key; both are
treated as client-reported, unverified identity. `fingerprint_pro` is accepted
too, but no verification call exists in this release, so it is scored like the
other two.

The tracking worker stores an event only when its `slug` resolves to a live
link, so create the link first.

## Working on `web/tracker`

The tracker is a standalone bundle, not a full SPA, and has no dev server
script. Build and test it:

```bash
cd web/tracker
npm install
npm run build      # tsc --noEmit && vite build; outputs web/tracker/dist/tracker.js
npm test           # vitest run (72 tests at milestone close)
```

The bundle is **not served by the backend in this milestone**. To try it
manually, serve `web/tracker/dist/tracker.js` and a test page that embeds it
from the same origin as the public listener's tracking endpoints (for example
behind a local reverse proxy in front of `http://127.0.0.1:8080`).

## Running Playwright end-to-end tests

The Playwright suite (`web/admin/e2e/`) starts the real backend binary
automatically. Point `URL_SHORTENER_BIN` at the binary if it is not in the
default location (`cmake-build/url_shortener`):

```bash
cd web/admin
npm run e2e:install                      # once: playwright install chromium
npm run e2e                              # uses cmake-build/url_shortener
URL_SHORTENER_BIN=/path/to/binary npm run e2e
```

If the default binary is missing, a local run skips the suite; with
`URL_SHORTENER_BIN` or `CI` set, the run fails instead. The setup rebuilds
`web/admin/dist` when it is missing or older than the sources
(`ADMIN_E2E_REBUILD=1` forces a rebuild).

The global setup (`e2e/global-setup.ts`) starts six backend instances inside
one owner-only temp directory, all bound to loopback only, with link metadata
in SQLite files there. All are stopped and the temp directory is removed after
the run. See [testing.md](testing.md) for what
each instance is for.

## Unit tests

```bash
cd web/admin
npm test           # Vitest single pass (vitest run)
npm run test:watch # watch mode

cd web/tracker
npm test           # Vitest single pass (no watch)
```
