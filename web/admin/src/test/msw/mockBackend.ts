import { HttpResponse } from 'msw';

/**
 * In-memory stand-in for the admin listener's session state, shared by all
 * MSW handlers. It models the contract of ADR 0004 §2/§4/§7 only; the real
 * session lives in an `HttpOnly` cookie the SPA cannot see, so the mock keeps
 * "who is signed in" here instead of in a cookie.
 *
 * Every value that looks like a credential is assembled at runtime from
 * harmless fragments - there are no literal secrets in the test sources.
 */

/** Identity payload fields of `auth.me` (ADR 0004 §6), minus the CSRF token. */
export interface MockIdentity {
  username: string;
  role: string;
  permissions: string[];
}

/**
 * What the real `auth.me` lists for the read-only role, in its order
 * (pinned by `e2e/contract.spec.ts`). The identity-explorer and audit-log
 * hints are **not** among them: those areas are Admin-only.
 */
const READ_ONLY_PERMISSIONS = [
  'analytics:read',
  'url_pairs:read',
  'settings:read',
  'exports:create_aggregate',
];

/** `admin` role identity with the real listener's permission list. */
export const ADMIN_IDENTITY: MockIdentity = {
  username: 'alice',
  role: 'admin',
  permissions: [
    ...READ_ONLY_PERMISSIONS,
    'url_pairs:write',
    'visitor_profiles:read',
    'fingerprints:read',
    'ips:read',
    'exports:create_raw',
    'console_users:manage',
    'audit_log:read',
  ],
};

/** `read-only` role identity (registry `read` permission only). */
export const READ_ONLY_IDENTITY: MockIdentity = {
  username: 'bob',
  role: 'read-only',
  permissions: [...READ_ONLY_PERMISSIONS],
};

/** Fake sign-in secret accepted for every mock account. */
export const MOCK_PASSPHRASE = ['correct', 'horse', 'battery'].join('-');

/** Builds a 64-hex string shaped like the server's derived CSRF value. */
function fakeCsrfValue(seed: number): string {
  return seed.toString(16).padStart(2, '0').repeat(32);
}

/** One request seen by a mock handler (headers only - never a body). */
export interface RecordedRequest {
  method: string;
  /** Path including the query string, e.g. `/admin/api/v1/auth/me`. */
  path: string;
  headers: Headers;
}

interface MockBackendState {
  /** Who the "cookie" currently identifies; `null` = no session. */
  session: MockIdentity | null;
  /** CSRF value bound to the current session. */
  csrf: string;
  /** Accounts that can sign in with {@link MOCK_PASSPHRASE}. */
  accounts: MockIdentity[];
  /** When `true`, `POST /auth/login` answers `429` before any check. */
  loginThrottled: boolean;
  /** How many more read requests answer `429 rate_limited`. */
  rateLimitedReads: number;
  /** How many more mutation requests answer `429 rate_limited`. */
  rateLimitedMutations: number;
  /** Every request the handlers saw, oldest first. */
  requests: RecordedRequest[];
}

let csrfSeed = 0xa0;
let requestCounter = 0;

function initialState(): MockBackendState {
  return {
    session: null,
    csrf: fakeCsrfValue(csrfSeed),
    accounts: [ADMIN_IDENTITY, READ_ONLY_IDENTITY],
    loginThrottled: false,
    rateLimitedReads: 0,
    rateLimitedMutations: 0,
    requests: [],
  };
}

let state = initialState();

/** Test-facing controls and inspection of the mock backend. */
export const mockBackend = {
  /** Restores the pristine state: nobody signed in, nothing recorded. */
  reset(): void {
    csrfSeed = 0xa0;
    requestCounter = 0;
    state = initialState();
  },
  /**
   * Makes `identity` the signed-in user, as if a login had already happened
   * (mints a fresh CSRF value).
   */
  signIn(identity: MockIdentity): void {
    csrfSeed += 1;
    state.session = identity;
    state.csrf = fakeCsrfValue(csrfSeed);
  },
  /** Drops the session, as an idle/absolute expiry would. */
  expireSession(): void {
    state.session = null;
  },
  /** Turns login throttling on or off. */
  setLoginThrottled(throttled: boolean): void {
    state.loginThrottled = throttled;
  },
  /**
   * Makes the per-session **read** budget look spent: the next `count`
   * read requests (all of them by default) answer `429 rate_limited`
   * through {@link rejectIfRateLimited}; `0` restores normal service.
   * Mutations are not affected: they have their own budget
   * ({@link mockBackend.rateLimitMutations}).
   *
   * @param count How many requests to refuse.
   */
  rateLimitReads(count = Number.POSITIVE_INFINITY): void {
    state.rateLimitedReads = count;
  },
  /**
   * Spends one refusal of `rateLimitReads`.
   *
   * @returns Whether the current request is over the budget.
   */
  takeRateLimit(): boolean {
    if (state.rateLimitedReads <= 0) {
      return false;
    }
    state.rateLimitedReads -= 1;
    return true;
  },
  /**
   * Makes the per-session **mutation** budget look spent (the real one is
   * separate from the read budget and smaller: 30 per 60 s by default
   * against 120): the next `count` mutating requests (all of them by
   * default) answer `429 rate_limited` through
   * {@link rejectIfMutationRateLimited}; `0` restores normal service.
   * Reads are not affected.
   *
   * @param count How many mutations to refuse.
   */
  rateLimitMutations(count = Number.POSITIVE_INFINITY): void {
    state.rateLimitedMutations = count;
  },
  /**
   * Spends one refusal of `rateLimitMutations`.
   *
   * @returns Whether the current mutation is over the budget.
   */
  takeMutationRateLimit(): boolean {
    if (state.rateLimitedMutations <= 0) {
      return false;
    }
    state.rateLimitedMutations -= 1;
    return true;
  },
  /** The signed-in identity, or `null`. */
  get session(): MockIdentity | null {
    return state.session;
  },
  /** The CSRF value the server expects for the current session. */
  get csrf(): string {
    return state.csrf;
  },
  /** Whether logins are currently throttled. */
  get loginThrottled(): boolean {
    return state.loginThrottled;
  },
  /** Finds a mock account by username. */
  findAccount(username: string): MockIdentity | undefined {
    return state.accounts.find((account) => account.username === username);
  },
  /** Every recorded request, oldest first. */
  get requests(): readonly RecordedRequest[] {
    return state.requests;
  },
  /** Recorded requests for one method + API path (query string ignored). */
  requestsTo(method: string, path: string): RecordedRequest[] {
    return state.requests.filter(
      (entry) =>
        entry.method === method && entry.path.split('?')[0] === path,
    );
  },
  /** Records a request; every handler calls this first. */
  record(request: Request): void {
    const url = new URL(request.url);
    state.requests.push({
      method: request.method,
      path: `${url.pathname}${url.search}`,
      headers: new Headers(request.headers),
    });
  },
};

/**
 * Builds the single admin error envelope
 * `{error:{code,message,request_id}}` (ADR 0004 §7, plan.md C4).
 */
export function apiErrorResponse(
  status: number,
  code: string,
  message: string,
): Response {
  requestCounter += 1;
  const requestId = `req_test_${String(requestCounter)}`;
  return HttpResponse.json(
    { error: { code, message, request_id: requestId } },
    { status, headers: { 'X-Request-Id': requestId } },
  );
}

/**
 * The listener's answer to a mutating request whose content type is not
 * `application/json`: `415 unsupported_media_type`.
 */
export function unsupportedMediaTypeResponse(): Response {
  return apiErrorResponse(
    415,
    'unsupported_media_type',
    'Content-Type must be application/json',
  );
}

/**
 * The listener's terminal answer for an unknown `/admin/api/v1/...` route.
 * It sits behind the session check, so an anonymous caller gets `401`.
 */
export function unknownRouteResponse(): Response {
  if (mockBackend.session === null) {
    return apiErrorResponse(401, 'not_authenticated', 'not authenticated');
  }
  return apiErrorResponse(404, 'not_found', 'Route not found');
}

/** The `200` identity body `{username, role, permissions[], csrf_token}`. */
export function identityResponse(identity: MockIdentity): Response {
  return HttpResponse.json({
    username: identity.username,
    role: identity.role,
    permissions: identity.permissions,
    csrf_token: mockBackend.csrf,
  });
}

function isJsonContentType(request: Request): boolean {
  const contentType = request.headers.get('Content-Type') ?? '';
  return contentType.split(';')[0]?.trim().toLowerCase() === 'application/json';
}

const MUTATING = new Set(['POST', 'PUT', 'PATCH', 'DELETE']);

/**
 * The session middleware every non-login admin route sits behind. Later
 * tasks' handlers call this first and return its result when non-null.
 *
 * The order of the checks is the real listener's: session first, then the
 * content type, then CSRF.
 *
 * @returns `401 not_authenticated` without a session; for mutating methods
 *   `415 unsupported_media_type` without a JSON content type and `403
 *   csrf_failed` without the matching `X-CSRF-Token`; otherwise `null`
 *   (request allowed).
 */
export function rejectUnlessAuthorized(request: Request): Response | null {
  if (mockBackend.session === null) {
    return apiErrorResponse(401, 'not_authenticated', 'not authenticated');
  }
  if (MUTATING.has(request.method)) {
    if (!isJsonContentType(request)) {
      return unsupportedMediaTypeResponse();
    }
    if (request.headers.get('X-CSRF-Token') !== mockBackend.csrf) {
      return apiErrorResponse(403, 'csrf_failed', 'csrf validation failed');
    }
  }
  return null;
}

/** `Retry-After` (seconds) of the mock's read-budget `429` answers. */
export const MOCK_RETRY_AFTER_SECONDS = 42;

/**
 * `Retry-After` (seconds) of the mock's mutation-budget `429` answers;
 * deliberately different from {@link MOCK_RETRY_AFTER_SECONDS}, so a test
 * can tell which budget an answer came from.
 */
export const MOCK_MUTATION_RETRY_AFTER_SECONDS = 17;

/**
 * The per-session read budget of the admin routes. A handler calls this
 * right after {@link rejectUnlessAuthorized} (the budget is counted per
 * session, so an anonymous request is `401` first).
 *
 * @returns `429 rate_limited` in the common error envelope, with a
 *   `Retry-After` header in whole seconds as the real listener sends it,
 *   while `mockBackend.rateLimitReads` is in effect; otherwise `null`.
 */
export function rejectIfRateLimited(): Response | null {
  if (!mockBackend.takeRateLimit()) {
    return null;
  }
  const response = apiErrorResponse(429, 'rate_limited', 'too many requests');
  response.headers.set('Retry-After', String(MOCK_RETRY_AFTER_SECONDS));
  return response;
}

/**
 * The per-session mutation budget. A mutating handler calls this right
 * after {@link rejectUnlessAuthorized}: as on the real listener, a request
 * without a session, a JSON content type or the CSRF token is refused
 * before it can spend the budget.
 *
 * @returns `429 rate_limited` with the mutation budget's `Retry-After`
 *   while `mockBackend.rateLimitMutations` is in effect; otherwise `null`.
 */
export function rejectIfMutationRateLimited(): Response | null {
  if (!mockBackend.takeMutationRateLimit()) {
    return null;
  }
  const response = apiErrorResponse(429, 'rate_limited', 'too many requests');
  response.headers.set(
    'Retry-After',
    String(MOCK_MUTATION_RETRY_AFTER_SECONDS),
  );
  return response;
}

/** Whether a login request carries the JSON content type the server needs. */
export function hasJsonContentType(request: Request): boolean {
  return isJsonContentType(request);
}
