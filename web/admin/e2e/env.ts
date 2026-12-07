/**
 * Hand-off between `global-setup.ts` (which launches the real backend) and
 * the spec files. Playwright workers are separate processes started after
 * the global setup, so the values travel in the process environment. They
 * are generated per run and never written to disk.
 */

/** Environment variable names used for the hand-off. */
export const ENV = {
  /** Origin of the admin listener, e.g. `http://127.0.0.1:54321`. */
  origin: 'ADMIN_E2E_ORIGIN',
  /** Username of the seeded first admin. */
  username: 'ADMIN_E2E_USERNAME',
  /** Runtime-generated sign-in secret of the seeded first admin. */
  passphrase: 'ADMIN_E2E_PASSPHRASE',
  /**
   * Origin of the admin listener of the third backend, whose login budget
   * `zz-login-throttle.spec.ts` exhausts.
   */
  throttleOrigin: 'ADMIN_E2E_THROTTLE_ORIGIN',
  /** `--admin-login-rate-limit` that third backend was started with. */
  loginRateLimit: 'ADMIN_E2E_LOGIN_RATE_LIMIT',
  /**
   * Origin of the admin listener of the fourth backend, whose identity
   * read budget one contract test exhausts; otherwise unused ("quiet").
   */
  identityBudgetOrigin: 'ADMIN_E2E_IDENTITY_BUDGET_ORIGIN',
  /** `--admin-identity-rate-limit` that fourth backend was started with. */
  identityRateLimit: 'ADMIN_E2E_IDENTITY_RATE_LIMIT',
  /**
   * Origin of the admin listener of the second, analytics backend (the one
   * whose public listener served the seeded redirects).
   */
  analyticsOrigin: 'ADMIN_E2E_ANALYTICS_ORIGIN',
  /**
   * Origin of the PUBLIC listener of the analytics backend (loopback
   * only): where the link specs request real redirects.
   */
  analyticsPublicOrigin: 'ADMIN_E2E_ANALYTICS_PUBLIC_ORIGIN',
  /**
   * Origin of the admin listener of the fifth backend, the only one
   * started with visitor tracking enabled.
   */
  trackingOrigin: 'ADMIN_E2E_TRACKING_ORIGIN',
  /**
   * Origin of the PUBLIC listener of the tracking backend (loopback
   * only): where `POST /api/v1/tracking/*` is live.
   */
  trackingPublicOrigin: 'ADMIN_E2E_TRACKING_PUBLIC_ORIGIN',
  /**
   * Origin of the admin listener of the sixth backend, which
   * `exports.spec.ts` alone works on.
   */
  exportsOrigin: 'ADMIN_E2E_EXPORTS_ORIGIN',
  /** Origin of the PUBLIC listener of the exports backend (loopback only). */
  exportsPublicOrigin: 'ADMIN_E2E_EXPORTS_PUBLIC_ORIGIN',
  /**
   * The analytics hash salt the exports backend was started with
   * (generated per run): the settings test proves it is served nowhere.
   */
  exportsSalt: 'ADMIN_E2E_EXPORTS_SALT',
  /** JSON {@link Traffic}: the redirects the global setup generated. */
  traffic: 'ADMIN_E2E_TRAFFIC',
  /** Set (to a human-readable reason) when the backend is unavailable. */
  skipReason: 'ADMIN_E2E_SKIP_REASON',
} as const;

/** Description shown for every skipped test when the backend is missing. */
export const SKIP_DESCRIPTION =
  'admin e2e backend unavailable - see the message printed by the global setup';

/**
 * Whether the suite must be skipped (the backend binary is not built).
 *
 * @returns `true` when the global setup could not provide a backend.
 */
export function backendUnavailable(): boolean {
  return (process.env[ENV.skipReason] ?? '') !== '';
}

function required(name: string): string {
  const value = process.env[name];
  if (value === undefined || value === '') {
    throw new Error(`e2e: ${name} is not set - did the global setup run?`);
  }
  return value;
}

/** What a spec needs to know about the running backend. */
export interface Backend {
  /** Origin of the admin listener (scheme + loopback host + port). */
  origin: string;
  /** `host:port` authority of the admin listener. */
  authority: string;
  /** TCP port of the admin listener. */
  port: number;
  /** Seeded admin username. */
  username: string;
  /** Seeded admin sign-in secret. */
  passphrase: string;
  /** Login attempts the throttle backend ({@link throttleUrl}) allows per window. */
  loginRateLimit: number;
}

/**
 * Reads the hand-off values.
 *
 * @returns The running backend's coordinates and the seeded credentials.
 * @throws Error when the global setup did not run or the suite is skipped.
 */
export function backend(): Backend {
  const origin = required(ENV.origin);
  const url = new URL(origin);
  return {
    origin,
    authority: url.host,
    port: Number(url.port),
    username: required(ENV.username),
    passphrase: required(ENV.passphrase),
    loginRateLimit: Number(required(ENV.loginRateLimit)),
  };
}

/**
 * Absolute URL of a path on the admin listener.
 *
 * @param path Absolute path, e.g. `/admin/dashboard`.
 * @returns `origin + path`.
 */
export function appUrl(path: string): string {
  return `${required(ENV.origin)}${path}`;
}

/**
 * Absolute URL of a path on the admin listener of the analytics backend
 * (same seeded admin, its own links and click events).
 *
 * @param path Absolute path, e.g. `/admin/dashboard`.
 * @returns `origin + path`.
 */
export function analyticsUrl(path: string): string {
  return `${required(ENV.analyticsOrigin)}${path}`;
}

/**
 * Absolute URL of a path on the admin listener of the throttle backend
 * (same seeded admin, a login budget of {@link Backend.loginRateLimit}).
 *
 * @param path Absolute path, e.g. `/admin/login`.
 * @returns `origin + path`.
 */
export function throttleUrl(path: string): string {
  return `${required(ENV.throttleOrigin)}${path}`;
}

/**
 * Absolute URL of a path on the admin listener of the identity-budget
 * backend (same seeded admin, an identity read budget of
 * {@link identityRateLimit} per session and 60 s).
 *
 * @param path Absolute path, e.g. `/admin/api/v1/ips`.
 * @returns `origin + path`.
 */
export function identityBudgetUrl(path: string): string {
  return `${required(ENV.identityBudgetOrigin)}${path}`;
}

/**
 * The identity read budget of the identity-budget backend.
 *
 * @returns Requests per session and 60 s window.
 * @throws Error when the global setup did not run or the suite is skipped.
 */
export function identityRateLimit(): number {
  return Number(required(ENV.identityRateLimit));
}

/**
 * Absolute URL of a path on the PUBLIC listener of the analytics backend,
 * e.g. `/lnk-view` (the short link itself). The server is started with
 * this origin as its `--shortener-base-domain`, so it is also the origin
 * of every `short_url` that backend returns.
 *
 * @param path Absolute path.
 * @returns `origin + path`.
 */
export function analyticsPublicUrl(path: string): string {
  return `${required(ENV.analyticsPublicOrigin)}${path}`;
}

/**
 * Absolute URL of a path on the admin listener of the tracking backend
 * (same seeded admin; visitor tracking enabled; its links and identity
 * rows are created by `tracking.ts`).
 *
 * @param path Absolute path, e.g. `/admin/visitor-profiles`.
 * @returns `origin + path`.
 */
export function trackingUrl(path: string): string {
  return `${required(ENV.trackingOrigin)}${path}`;
}

/**
 * Absolute URL of a path on the PUBLIC listener of the tracking backend,
 * e.g. `/api/v1/tracking/fingerprint`.
 *
 * @param path Absolute path.
 * @returns `origin + path`.
 */
export function trackingPublicUrl(path: string): string {
  return `${required(ENV.trackingPublicOrigin)}${path}`;
}

/**
 * Absolute URL of a path on the admin listener of the exports backend
 * (same seeded admin; the links of `EXPORT_LINKS`; default budgets).
 *
 * @param path Absolute path, e.g. `/admin/exports`.
 * @returns `origin + path`.
 */
export function exportsUrl(path: string): string {
  return `${required(ENV.exportsOrigin)}${path}`;
}

/**
 * Absolute URL of a path on the PUBLIC listener of the exports backend,
 * e.g. `/exp-a` (the short link itself).
 *
 * @param path Absolute path.
 * @returns `origin + path`.
 */
export function exportsPublicUrl(path: string): string {
  return `${required(ENV.exportsPublicOrigin)}${path}`;
}

/**
 * The analytics hash salt of the exports backend.
 *
 * @returns The salt (64 hex digits). Never print it.
 * @throws Error when the global setup did not run or the suite is skipped.
 */
export function exportsSalt(): string {
  return required(ENV.exportsSalt);
}

/** The redirect attempts the global setup sent to the public listener. */
export interface Traffic {
  /** Epoch second just before the first attempt. */
  from: number;
  /** Epoch second just after the last attempt. */
  to: number;
  /** All attempts. */
  redirects: number;
  /** Attempts answered with a redirect (3xx). */
  successful: number;
  /** Attempts answered with anything else (unknown or disabled link). */
  failed: number;
  /** Successful attempts per slug. */
  bySlug: Record<string, number>;
  /** Links of the analytics backend that are active. */
  activeLinks: number;
}

/**
 * Reads what the global setup recorded about the generated redirects.
 *
 * @returns The traffic summary.
 * @throws Error when the global setup did not run or the suite is skipped.
 */
export function traffic(): Traffic {
  return JSON.parse(required(ENV.traffic)) as Traffic;
}

/** API prefix of the admin listener. */
export const API = '/admin/api/v1';
