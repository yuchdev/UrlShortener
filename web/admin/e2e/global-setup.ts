import { spawn, spawnSync, type ChildProcess } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import {
  chmodSync,
  closeSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  openSync,
  readdirSync,
  readFileSync,
  realpathSync,
  rmSync,
  statSync,
  writeFileSync,
} from 'node:fs';
import { connect, createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import { API, ENV, type Traffic } from './env';
import {
  ALL_LINKS,
  ANALYTICS_HITS,
  ANALYTICS_LINKS,
  EXPORT_LINKS,
  PAST_EXPIRY,
  TOUCHED_SLUG,
  type SeedLink,
} from './seed';

/**
 * Playwright global setup: stands up the REAL admin backend for the run.
 *
 *  1. Locates `cmake-build/url_shortener` (override: `URL_SHORTENER_BIN`).
 *     This script never builds the C++ binary. If it is missing, the run
 *     FAILS with a clear message when the binary was asked for by name
 *     (`URL_SHORTENER_BIN` is set) or the run is a CI run (`CI` is set):
 *     a green run that tested nothing must not pass for a result. Only a
 *     local run with the default path skips the suite instead.
 *  2. Builds `dist/` when it is missing or older than the sources
 *     (`ADMIN_E2E_REBUILD=1` forces a rebuild).
 *  3. Creates an owner-only temp directory, seeds the first admin through the
 *     `admin-create-first-admin` CLI with a secret generated here and piped
 *     on stdin, and launches the binary with the admin listener on a free
 *     loopback port. Its public listener is disabled, so this instance
 *     binds nothing but `127.0.0.1`.
 *  3a. Link metadata lives in a SQLite file inside the temp directory
 *     (`--storage-config`): the default in-memory backend is per process,
 *     so links seeded by another process would be invisible to the server.
 *     The links of `seed.ts` are created through the binary's `serve-stdio`
 *     command transport before the server starts; storage files are never
 *     written directly.
 *  4. Waits until the listener answers, then hands the coordinates to the
 *     workers through the environment (see `env.ts`).
 *  5. Starts a SECOND instance for the analytics specs, in its own
 *     sub-directory with its own admin store and links (`ANALYTICS_LINKS`),
 *     and with the PUBLIC listener enabled on a free high port: click
 *     events only come from real redirects, and they live in the memory of
 *     the process that served them. `ANALYTICS_HITS` are then requested on
 *     that listener over `127.0.0.1`, never following a redirect, and the
 *     outcome is handed to the specs (`ENV.traffic`). The first instance is
 *     untouched, so the per-link statistics the URL-pairs specs pin stay
 *     at zero.
 *
 *     The same instance backs the link specs (`link-*.spec.ts`): it also
 *     holds `LINK_PAGE_LINKS`, its public origin is handed to the workers
 *     (`ENV.analyticsPublicOrigin`) so they can request real redirects
 *     themselves, and it is started with that origin as
 *     `--shortener-base-domain`, so the `short_url` it returns is the real
 *     address of the short link. Every mutation of the suite happens on
 *     this instance. Its per-session budgets are the defaults - 120 reads
 *     and 30 mutations per 60 s (`--admin-list-rate-limit`,
 *     `--admin-mutation-rate-limit`) - which every spec stays below by
 *     signing in per test (a session of its own); the one spec that
 *     spends a mutation budget does so in a session of its own.
 *
 *     The public listener is started with `--http-bind-address 127.0.0.1`
 *     (its default is `0.0.0.0`), so like the admin listeners it is
 *     reachable from this machine only: an e2e run binds no non-loopback
 *     port. A binary that predates the flag refuses to start with it; the
 *     setup then fails with the server log tail - rebuild the binary.
 *
 *  6. Starts a THIRD instance (admin listener only, same seeded admin, no
 *     links) with a login budget of a few attempts, for
 *     `zz-login-throttle.spec.ts` only: exhausting the throttle must not
 *     depend on how many sign-ins fit into a minute on this machine, and
 *     must not lock anything else out.
 *
 *  7. Starts a FOURTH instance (admin listener only, same seeded admin, no
 *     links) with an identity read budget of a few requests
 *     (`--admin-identity-rate-limit`), for the one contract test that
 *     spends that budget on purpose. Being otherwise unused it is also
 *     the "quiet" backend of the contract test on refused requests, whose
 *     audit rows are bounded per peer (and every request of a run comes
 *     from `127.0.0.1`). The other instances get an identity
 *     budget far above what the suite reads, so that no spec can trip
 *     over the small default (30 per 60 s and session).
 *
 *  8. Starts a FIFTH instance for `identity-populated.spec.ts`: admin and
 *     public listener (loopback only, like the second), started with
 *     `--fingerprint-tracking-enabled true`, so that
 *     `POST /api/v1/tracking/*` on its public listener is live and its
 *     worker writes identity rows into its own admin store. It starts
 *     without links and without identity data; the spec creates both
 *     through the public listener (`tracking.ts`). Every tracking post of
 *     a run comes from `127.0.0.1`, so the per-peer tracking budget
 *     (default 60 per 60 s) is raised, and the worker's flush interval
 *     (default 500 ms per batch of 32) is shortened so the specs wait for
 *     the rows, not for the clock. No other instance has tracking on:
 *     their "Not collected yet" states stay what they were.
 *
 *  9. Starts a SIXTH instance for `exports.spec.ts`: admin and public
 *     listener (loopback only), the links of `EXPORT_LINKS`, default
 *     budgets. The spec sends it real redirects - a few thousand for the
 *     over-cap case - and exports them; it also reads this instance's
 *     audit log, which holds nothing but its own rows. Its analytics salt
 *     is handed to the spec (`ENV.exportsSalt`), which proves that the
 *     settings route does not serve it.
 *
 * The returned function is the global teardown: it stops all processes
 * and removes the temp directory. The same cleanup also runs if the setup fails
 * half-way or the runner is interrupted.
 */

const ADMIN_DIR = resolve(fileURLToPath(new URL('..', import.meta.url)));
const REPO_ROOT = resolve(ADMIN_DIR, '..', '..');
const DIST_DIR = join(ADMIN_DIR, 'dist');
const DEFAULT_BINARY = join(REPO_ROOT, 'cmake-build', 'url_shortener');

const ADMIN_USERNAME = 'e2eadmin';
/**
 * Login attempts per 60 s window of the two backends the specs work on,
 * counted per peer (every sign-in of the suite comes from 127.0.0.1) and
 * per peer + username, successful ones included. Far above what the suite
 * needs - since Task 07.0 the specs also sign in as the console users
 * they create, several times per test - so that a slow machine can never
 * make a spec fail on the throttle.
 */
const LOGIN_RATE_LIMIT = 2000;
/**
 * The same budget on the third backend, which exists for
 * `zz-login-throttle.spec.ts` alone: that spec spends the budget on
 * purpose, and must manage to within one window however slow a login is
 * on a loaded machine. Nothing else signs in there.
 */
const THROTTLE_LOGIN_RATE_LIMIT = 8;
/**
 * Identity reads (`/visitor-profiles`, `/fingerprints`, `/ips` and what
 * hangs below them) per 60 s window and session on the backends the specs
 * work on. The server's default is 30; the contract spec alone sends
 * several times that from one session.
 */
const IDENTITY_RATE_LIMIT = 100_000;
/**
 * The same budget on the fourth backend, which exists for the one test
 * that spends it (`contract.spec.ts`, "a spent identity budget").
 */
const SMALL_IDENTITY_RATE_LIMIT = 6;
/**
 * Tracking posts per 60 s window and peer on the fifth backend
 * (`--fingerprint-tracking-rate-limit`; the server's default is 60, and
 * every post of a run comes from 127.0.0.1).
 */
const TRACKING_RATE_LIMIT = 100_000;
/**
 * Flush interval of the tracking worker on the fifth backend, in
 * milliseconds (`--fingerprint-tracking-flush-interval-ms`; the default
 * is 500): the worker writes one batch of up to 32 events per interval.
 */
const TRACKING_FLUSH_INTERVAL_MS = 50;
const READY_TIMEOUT_MS = 20_000;
const STOP_TIMEOUT_MS = 5_000;
const LAUNCH_ATTEMPTS = 3;

function log(message: string): void {
  console.log(`[admin-e2e] ${message}`);
}

/** Newest modification time below `path` (a file or a directory tree). */
function newestMtimeMs(path: string): number {
  const stats = statSync(path);
  if (!stats.isDirectory()) {
    return stats.mtimeMs;
  }
  let newest = 0;
  for (const entry of readdirSync(path)) {
    newest = Math.max(newest, newestMtimeMs(join(path, entry)));
  }
  return newest;
}

/** Builds `dist/` unless an up-to-date one is already there. */
function ensureDist(): void {
  const indexHtml = join(DIST_DIR, 'index.html');
  const inputs = [
    'src',
    'index.html',
    'package.json',
    'package-lock.json',
    'tsconfig.json',
    'vite.config.ts',
  ].map((name) => join(ADMIN_DIR, name));

  let reason: string | null = null;
  if (process.env.ADMIN_E2E_REBUILD === '1') {
    reason = 'ADMIN_E2E_REBUILD=1';
  } else if (!existsSync(indexHtml)) {
    reason = 'dist/ is missing';
  } else {
    const builtAt = statSync(indexHtml).mtimeMs;
    const sourcesAt = Math.max(...inputs.map(newestMtimeMs));
    if (sourcesAt > builtAt) {
      reason = 'dist/ is older than the sources';
    }
  }
  if (reason === null) {
    log('reusing the existing dist/');
    return;
  }

  log(`building the SPA (${reason})`);
  const build = spawnSync('npm', ['run', 'build'], {
    cwd: ADMIN_DIR,
    stdio: ['ignore', 'ignore', 'inherit'],
  });
  if (build.status !== 0 || !existsSync(indexHtml)) {
    throw new Error('admin e2e: `npm run build` failed');
  }
}

/** Asks the kernel for a currently free loopback TCP port. */
function freePort(): Promise<number> {
  return new Promise((resolvePort, reject) => {
    const probe = createServer();
    probe.once('error', reject);
    probe.listen(0, '127.0.0.1', () => {
      const address = probe.address();
      probe.close(() => {
        if (address !== null && typeof address === 'object') {
          resolvePort(address.port);
        } else {
          reject(new Error('admin e2e: could not allocate a port'));
        }
      });
    });
  });
}

function hasExited(child: ChildProcess): boolean {
  return child.exitCode !== null || child.signalCode !== null;
}

function sleep(ms: number): Promise<void> {
  return new Promise((done) => setTimeout(done, ms));
}

/** Last lines of the server log (the server never logs secrets). */
function logTail(path: string): string {
  try {
    return readFileSync(path, 'utf8').split('\n').slice(-15).join('\n');
  } catch {
    return '(no server log)';
  }
}

/**
 * Polls the listener until it answers an anonymous `auth/me` with `401`.
 *
 * @returns `true` when ready, `false` when the process exited first or the
 *   timeout elapsed.
 */
async function waitUntilReady(
  child: ChildProcess,
  origin: string,
): Promise<boolean> {
  const deadline = Date.now() + READY_TIMEOUT_MS;
  while (Date.now() < deadline) {
    if (hasExited(child)) {
      return false;
    }
    try {
      const response = await fetch(`${origin}${API}/auth/me`, {
        signal: AbortSignal.timeout(1_000),
      });
      await response.arrayBuffer();
      if (response.status === 401) {
        return true;
      }
    } catch {
      // Not listening yet.
    }
    await sleep(100);
  }
  return false;
}

/** Whether something accepts TCP connections on a loopback port. */
function portOpen(port: number): Promise<boolean> {
  return new Promise((done) => {
    const socket = connect({ host: '127.0.0.1', port });
    const finish = (open: boolean): void => {
      socket.destroy();
      done(open);
    };
    socket.setTimeout(1_000, () => {
      finish(false);
    });
    socket.once('connect', () => {
      finish(true);
    });
    socket.once('error', () => {
      finish(false);
    });
  });
}

/** Polls until the public listener accepts connections. */
async function waitUntilPublicReady(
  child: ChildProcess,
  port: number,
): Promise<boolean> {
  const deadline = Date.now() + READY_TIMEOUT_MS;
  while (Date.now() < deadline) {
    if (hasExited(child)) {
      return false;
    }
    if (await portOpen(port)) {
      return true;
    }
    await sleep(100);
  }
  return false;
}

/** One response line of the `serve-stdio` transport. */
interface StdioResponse {
  ok: boolean;
  result?: { created_at?: string; updated_at?: string };
  error?: { code: string; message: string };
}

type StdioCommand = [command: string, args: Record<string, unknown>];

function createCommand(link: SeedLink): StdioCommand {
  return [
    'link.create',
    {
      target_url: link.url,
      slug: link.slug,
      tags: link.tags,
      ...(link.campaign === undefined
        ? {}
        : { campaign: { name: link.campaign, source: 'e2e' } }),
      ...(link.status === 'expired' ? { expires_at: PAST_EXPIRY } : {}),
    },
  ];
}

/**
 * Runs commands through `url_shortener serve-stdio` as the local operator.
 *
 * @returns The newest `created_at` / `updated_at` second (epoch) reported.
 * @throws Error when the process fails or any command is refused.
 */
function runCommands(
  binary: string,
  cwd: string,
  storageConfig: string,
  commands: readonly StdioCommand[],
): number {
  const input = commands
    .map(([command, args]) => JSON.stringify({ v: 1, command, args }))
    .join('\n');
  const run = spawnSync(
    binary,
    ['serve-stdio', '--storage-config', storageConfig],
    { cwd, input: `${input}\n`, encoding: 'utf8' },
  );
  if (run.status !== 0) {
    throw new Error(
      `admin e2e: serve-stdio failed (exit ${String(run.status)})`,
    );
  }
  const lines = run.stdout.split('\n').filter((line) => line.trim() !== '');
  if (lines.length !== commands.length) {
    throw new Error(
      `admin e2e: serve-stdio answered ${String(lines.length)} of ` +
        `${String(commands.length)} commands`,
    );
  }
  let newest = 0;
  lines.forEach((line, index) => {
    const response = JSON.parse(line) as StdioResponse;
    if (!response.ok) {
      throw new Error(
        `admin e2e: ${commands[index]?.[0] ?? 'command'} was refused: ` +
          `${response.error?.code ?? 'unknown'}`,
      );
    }
    for (const stamp of [
      response.result?.created_at,
      response.result?.updated_at,
    ]) {
      const millis = stamp === undefined ? Number.NaN : Date.parse(stamp);
      if (!Number.isNaN(millis)) {
        newest = Math.max(newest, Math.floor(millis / 1000));
      }
    }
  });
  return newest;
}

/**
 * Seeds the links of `seed.ts` in two batches at least one whole second
 * apart, so the timestamps of the two batches differ.
 */
async function seedLinks(
  binary: string,
  cwd: string,
  storageConfig: string,
): Promise<void> {
  const older = ALL_LINKS.filter((link) => link.batch === 1);
  const newer = ALL_LINKS.filter((link) => link.batch === 2);
  const newestOlder = runCommands(
    binary,
    cwd,
    storageConfig,
    older.map(createCommand),
  );
  // Wait for the wall clock to leave the second batch 1 was stamped in.
  while (Math.floor(Date.now() / 1000) <= newestOlder) {
    await sleep(25);
  }
  runCommands(binary, cwd, storageConfig, [
    ...newer.map(createCommand),
    ['link.update', { slug: TOUCHED_SLUG, metadata: { owner: 'e2e' } }],
    ...newer
      .filter((link) => link.status === 'disabled')
      .map((link): StdioCommand => ['link.disable', { slug: link.slug }]),
    ...newer
      .filter((link) => link.status === 'deleted')
      .map((link): StdioCommand => ['link.delete', { slug: link.slug }]),
  ]);
  log(`seeded ${String(ALL_LINKS.length)} links through serve-stdio`);
}

/** Stops the process: SIGTERM, then SIGKILL after a grace period. */
async function stop(child: ChildProcess): Promise<void> {
  if (hasExited(child)) {
    return;
  }
  const exited = new Promise<void>((done) => {
    child.once('exit', () => done());
  });
  child.kill('SIGTERM');
  const graceful = await Promise.race([
    exited.then(() => true),
    sleep(STOP_TIMEOUT_MS).then(() => false),
  ]);
  if (!graceful) {
    child.kill('SIGKILL');
    await exited;
  }
}

/** Creates the first admin of a fresh admin store through the CLI. */
function createFirstAdmin(
  binary: string,
  cwd: string,
  dataDir: string,
  passphrase: string,
): void {
  mkdirSync(dataDir, { mode: 0o700 });
  const seeded = spawnSync(
    binary,
    [
      'admin-create-first-admin',
      '--username',
      ADMIN_USERNAME,
      '--password-stdin',
      '--admin-data-dir',
      dataDir,
    ],
    { cwd, input: `${passphrase}\n`, encoding: 'utf8' },
  );
  if (seeded.status !== 0) {
    throw new Error(
      `admin e2e: admin-create-first-admin failed ` +
        `(exit ${String(seeded.status)}): ${seeded.stderr.trim()}`,
    );
  }
}

/** Writes the SQLite storage config of one instance; returns its path. */
function writeStorageConfig(dir: string): string {
  const storageConfig = join(dir, 'storage.yaml');
  writeFileSync(
    storageConfig,
    'metadata:\n' +
      '  backend: sqlite\n' +
      `  sqlite_path: ${join(dir, 'links.sqlite3')}\n`,
    { mode: 0o600 },
  );
  return storageConfig;
}

/**
 * Address the public listener of the analytics instance binds
 * (`--http-bind-address`): loopback, so nothing off this machine can reach
 * the throwaway store while the run lasts.
 */
const PUBLIC_BIND_ADDRESS = '127.0.0.1';

/** One running backend instance. */
interface Instance {
  /** The process. */
  child: ChildProcess;
  /** Origin of its admin listener. */
  origin: string;
  /** Origin of its public listener over loopback, when enabled. */
  publicOrigin: string | null;
  /** The analytics hash salt it was started with (generated per launch). */
  salt: string;
}

/**
 * Launches the binary from `dir` (its working directory, where it keeps its
 * runtime files) and waits until it answers; retried on a lost port race.
 *
 * @param track Receives every spawned process at once, so that the cleanup
 *   can kill it even if this function throws.
 * @param extraArgs Further command-line arguments of this instance.
 * @returns The running instance.
 * @throws Error when the instance does not become ready.
 */
async function launch(
  binary: string,
  dir: string,
  storageConfig: string,
  publicListener: boolean,
  track: (child: ChildProcess) => void,
  loginRateLimit: number = LOGIN_RATE_LIMIT,
  identityRateLimit: number = IDENTITY_RATE_LIMIT,
  extraArgs: readonly string[] = [],
): Promise<Instance> {
  const serverLog = join(dir, 'server.log');
  for (let attempt = 1; ; attempt += 1) {
    const port = await freePort();
    const publicPort = publicListener ? await freePort() : null;
    const origin = `http://127.0.0.1:${String(port)}`;
    const salt = randomBytes(32).toString('hex');
    const logFd = openSync(serverLog, 'a');
    let child: ChildProcess;
    try {
      child = spawn(
        binary,
        [
          ...(publicPort === null
            ? ['--http-enabled', 'false']
            : [
                '--http-port',
                String(publicPort),
                // Loopback only: the default would bind `0.0.0.0`.
                '--http-bind-address',
                PUBLIC_BIND_ADDRESS,
                // `short_url` then is the real address of the short link.
                '--shortener-base-domain',
                `http://${PUBLIC_BIND_ADDRESS}:${String(publicPort)}`,
              ]),
          '--admin-enabled',
          'true',
          '--admin-data-dir',
          join(dir, 'admin-data'),
          '--admin-port',
          String(port),
          '--admin-assets-dir',
          DIST_DIR,
          '--admin-login-rate-limit',
          String(loginRateLimit),
          '--admin-identity-rate-limit',
          String(identityRateLimit),
          '--storage-config',
          storageConfig,
          ...extraArgs,
        ],
        {
          cwd: dir,
          env: {
            ...process.env,
            URL_SHORTENER_ANALYTICS_HASH_SALT: salt,
          },
          stdio: ['ignore', logFd, logFd],
        },
      );
    } finally {
      closeSync(logFd);
    }
    track(child);
    if (
      port !== publicPort &&
      (await waitUntilReady(child, origin)) &&
      (publicPort === null || (await waitUntilPublicReady(child, publicPort)))
    ) {
      return {
        child,
        origin,
        salt,
        publicOrigin:
          publicPort === null
            ? null
            : `http://${PUBLIC_BIND_ADDRESS}:${String(publicPort)}`,
      };
    }
    await stop(child);
    if (attempt === LAUNCH_ATTEMPTS) {
      throw new Error(
        'admin e2e: the backend did not become ready. Server log tail:\n' +
          logTail(serverLog),
      );
    }
  }
}

/**
 * Requests `ANALYTICS_HITS` on the public listener, one after the other and
 * without following any redirect (the targets are never contacted).
 *
 * @returns What was sent and how it was answered.
 * @throws Error when a link that must redirect does not, or the reverse.
 */
async function generateTraffic(publicOrigin: string): Promise<Traffic> {
  const active = new Map(
    ANALYTICS_LINKS.filter((link) => link.status === 'active').map((link) => [
      link.slug,
      link.url,
    ]),
  );
  const summary: Traffic = {
    from: Math.floor(Date.now() / 1000) - 1,
    to: 0,
    redirects: 0,
    successful: 0,
    failed: 0,
    bySlug: {},
    activeLinks: active.size,
  };
  for (const path of ANALYTICS_HITS) {
    const response = await fetch(`${publicOrigin}${path}`, {
      redirect: 'manual',
      signal: AbortSignal.timeout(5_000),
    });
    await response.arrayBuffer();
    const slug = path.split('/').pop() ?? '';
    const target = active.get(slug);
    const redirected = response.status >= 300 && response.status < 400;
    if (
      redirected !== (target !== undefined) ||
      (redirected && response.headers.get('location') !== target)
    ) {
      throw new Error(
        `admin e2e: GET ${path} on the public listener answered ` +
          `${String(response.status)} unexpectedly`,
      );
    }
    summary.redirects += 1;
    if (redirected) {
      summary.successful += 1;
      summary.bySlug[slug] = (summary.bySlug[slug] ?? 0) + 1;
    } else {
      summary.failed += 1;
    }
  }
  summary.to = Math.floor(Date.now() / 1000) + 1;
  return summary;
}

export default async function globalSetup(): Promise<() => Promise<void>> {
  const requested = process.env.URL_SHORTENER_BIN;
  const binary = requested ?? DEFAULT_BINARY;
  if (!existsSync(binary)) {
    const reason =
      `backend binary not found at ${binary}; build it first ` +
      '(cmake --build cmake-build) or point URL_SHORTENER_BIN at it';
    if (requested !== undefined || process.env.CI !== undefined) {
      throw new Error(`admin e2e: ${reason}`);
    }
    console.warn(`[admin-e2e] SKIPPING all e2e tests: ${reason}`);
    process.env[ENV.skipReason] = reason;
    return () => Promise.resolve();
  }
  process.env[ENV.skipReason] = '';

  ensureDist();

  // Owner-only, symlink-free paths: the server refuses anything else.
  const root = mkdtempSync(join(realpathSync(tmpdir()), 'admin-e2e-'));
  chmodSync(root, 0o700);
  const analyticsDir = join(root, 'analytics');
  const children: ChildProcess[] = [];
  const track = (child: ChildProcess): void => {
    children.push(child);
  };
  let cleaned = false;

  const cleanupSync = (): void => {
    if (cleaned) {
      return;
    }
    cleaned = true;
    for (const child of children) {
      if (!hasExited(child)) {
        child.kill('SIGKILL');
      }
    }
    rmSync(root, { recursive: true, force: true });
  };
  const onSignal = (): void => {
    cleanupSync();
    process.exit(130);
  };
  process.once('exit', cleanupSync);
  process.once('SIGINT', onSignal);
  process.once('SIGTERM', onSignal);

  const teardown = async (): Promise<void> => {
    await Promise.all(children.map((child) => stop(child)));
    cleanupSync();
    process.removeListener('exit', cleanupSync);
    process.removeListener('SIGINT', onSignal);
    process.removeListener('SIGTERM', onSignal);
    log('backends stopped, temp directory removed');
  };

  try {
    // Generated per run; reaches the CLI on stdin and the workers through
    // the environment only. Both instances get the same first admin.
    const passphrase = randomBytes(24).toString('base64url');

    // Instance 1: admin listener only, the links of `seed.ts`.
    createFirstAdmin(binary, root, join(root, 'admin-data'), passphrase);
    // Persistent link store shared by the seeding process and the server.
    const storageConfig = writeStorageConfig(root);
    await seedLinks(binary, root, storageConfig);
    const main = await launch(binary, root, storageConfig, false, track);

    // Instance 2: admin + public listener, its own links and click events.
    mkdirSync(analyticsDir, { mode: 0o700 });
    createFirstAdmin(
      binary,
      analyticsDir,
      join(analyticsDir, 'admin-data'),
      passphrase,
    );
    const analyticsConfig = writeStorageConfig(analyticsDir);
    runCommands(binary, analyticsDir, analyticsConfig, [
      ...ANALYTICS_LINKS.map(createCommand),
      ...ANALYTICS_LINKS.filter((link) => link.status === 'disabled').map(
        (link): StdioCommand => ['link.disable', { slug: link.slug }],
      ),
    ]);
    const analytics = await launch(
      binary,
      analyticsDir,
      analyticsConfig,
      true,
      track,
    );
    if (analytics.publicOrigin === null) {
      throw new Error('admin e2e: the analytics backend has no public listener');
    }
    const traffic = await generateTraffic(analytics.publicOrigin);

    // Instance 3: admin listener only, no links, a tiny login budget.
    const throttleDir = join(root, 'throttle');
    mkdirSync(throttleDir, { mode: 0o700 });
    createFirstAdmin(
      binary,
      throttleDir,
      join(throttleDir, 'admin-data'),
      passphrase,
    );
    const throttle = await launch(
      binary,
      throttleDir,
      writeStorageConfig(throttleDir),
      false,
      track,
      THROTTLE_LOGIN_RATE_LIMIT,
    );

    // Instance 4: admin listener only, no links, a tiny identity budget.
    const identityDir = join(root, 'identity-budget');
    mkdirSync(identityDir, { mode: 0o700 });
    createFirstAdmin(
      binary,
      identityDir,
      join(identityDir, 'admin-data'),
      passphrase,
    );
    const identityBudget = await launch(
      binary,
      identityDir,
      writeStorageConfig(identityDir),
      false,
      track,
      LOGIN_RATE_LIMIT,
      SMALL_IDENTITY_RATE_LIMIT,
    );

    // Instance 5: admin + public listener, visitor tracking enabled.
    const trackingDir = join(root, 'tracking');
    mkdirSync(trackingDir, { mode: 0o700 });
    createFirstAdmin(
      binary,
      trackingDir,
      join(trackingDir, 'admin-data'),
      passphrase,
    );
    const tracking = await launch(
      binary,
      trackingDir,
      writeStorageConfig(trackingDir),
      true,
      track,
      LOGIN_RATE_LIMIT,
      IDENTITY_RATE_LIMIT,
      [
        '--fingerprint-tracking-enabled',
        'true',
        '--fingerprint-provider',
        'thumbmark',
        '--fingerprint-tracking-rate-limit',
        String(TRACKING_RATE_LIMIT),
        '--fingerprint-tracking-flush-interval-ms',
        String(TRACKING_FLUSH_INTERVAL_MS),
      ],
    );
    if (tracking.publicOrigin === null) {
      throw new Error('admin e2e: the tracking backend has no public listener');
    }
    // The server says so when the tracking routes and their worker are
    // live; without the line the flag was refused (an older binary, or
    // tracking forced off) and the populated-data spec could only time out.
    if (
      !readFileSync(join(trackingDir, 'server.log'), 'utf8').includes(
        'tracking_enabled',
      )
    ) {
      throw new Error(
        'admin e2e: the tracking backend did not enable tracking. ' +
          'Server log tail:\n' +
          logTail(join(trackingDir, 'server.log')),
      );
    }

    // Instance 6: admin + public listener, the links of the export spec.
    const exportsDir = join(root, 'exports');
    mkdirSync(exportsDir, { mode: 0o700 });
    createFirstAdmin(
      binary,
      exportsDir,
      join(exportsDir, 'admin-data'),
      passphrase,
    );
    const exportsConfig = writeStorageConfig(exportsDir);
    runCommands(binary, exportsDir, exportsConfig, [
      ...EXPORT_LINKS.map(createCommand),
      ...EXPORT_LINKS.filter((link) => link.status === 'disabled').map(
        (link): StdioCommand => ['link.disable', { slug: link.slug }],
      ),
    ]);
    const exportsBackend = await launch(
      binary,
      exportsDir,
      exportsConfig,
      true,
      track,
    );
    if (exportsBackend.publicOrigin === null) {
      throw new Error('admin e2e: the exports backend has no public listener');
    }

    process.env[ENV.exportsOrigin] = exportsBackend.origin;
    process.env[ENV.exportsPublicOrigin] = exportsBackend.publicOrigin;
    process.env[ENV.exportsSalt] = exportsBackend.salt;
    process.env[ENV.origin] = main.origin;
    process.env[ENV.analyticsOrigin] = analytics.origin;
    process.env[ENV.analyticsPublicOrigin] = analytics.publicOrigin;
    process.env[ENV.traffic] = JSON.stringify(traffic);
    process.env[ENV.username] = ADMIN_USERNAME;
    process.env[ENV.passphrase] = passphrase;
    process.env[ENV.throttleOrigin] = throttle.origin;
    process.env[ENV.loginRateLimit] = String(THROTTLE_LOGIN_RATE_LIMIT);
    process.env[ENV.identityBudgetOrigin] = identityBudget.origin;
    process.env[ENV.identityRateLimit] = String(SMALL_IDENTITY_RATE_LIMIT);
    process.env[ENV.trackingOrigin] = tracking.origin;
    process.env[ENV.trackingPublicOrigin] = tracking.publicOrigin;
    log(`backend ready at ${main.origin}/admin/`);
    log(
      `analytics backend ready at ${analytics.origin}/admin/ ` +
        `(public listener ${analytics.publicOrigin}, loopback only; ` +
        `${String(traffic.redirects)} redirect attempts sent)`,
    );
    log(
      `tracking backend ready at ${tracking.origin}/admin/ ` +
        `(public listener ${tracking.publicOrigin}, loopback only)`,
    );
    log(
      `exports backend ready at ${exportsBackend.origin}/admin/ ` +
        `(public listener ${exportsBackend.publicOrigin}, loopback only)`,
    );
    return teardown;
  } catch (error) {
    await teardown();
    throw error;
  }
}
