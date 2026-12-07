import { API_BASE_PATH } from '../app/config';

/**
 * The one HTTP client of the admin console.
 *
 * Every API module builds on this file; nothing else calls `fetch`. It owns:
 *  - the same-origin `/admin/api/v1` prefix (relative URLs only, so a request
 *    can never be pointed at another host);
 *  - `credentials: 'same-origin'`, which lets the browser attach the
 *    `HttpOnly` `admin_session` cookie that the SPA itself never reads;
 *  - `Content-Type: application/json` plus the `X-CSRF-Token` header on every
 *    mutating method (ADR 0004 §2);
 *  - parsing the single error envelope `{error:{code,message,request_id}}`
 *    into {@link ApiError} (ADR 0004 §7);
 *  - reporting `401` responses so the auth layer can drop the session.
 *
 * The CSRF token lives only in this module's memory. It is never logged,
 * never written to storage, and never put into a URL or an error.
 */

/** Header carrying the synchronizer CSRF token (ADR 0004 §2). */
export const CSRF_HEADER = 'X-CSRF-Token';

const MUTATING_METHODS: ReadonlySet<string> = new Set([
  'POST',
  'PUT',
  'PATCH',
  'DELETE',
]);

/** HTTP methods the client issues. */
export type ApiMethod = 'GET' | 'POST' | 'PUT' | 'PATCH' | 'DELETE';

/**
 * Error codes the console reacts to. The server vocabulary is the as-built
 * command codes plus the transport-only `not_authenticated` / `csrf_failed`
 * (ADR 0004 §7) and `unsupported_media_type` (`415`, a mutating request
 * without `Content-Type: application/json` - as observed on the real
 * listener); `network_error`, `invalid_response` and `http_error` are
 * produced by this client only.
 *
 * `invalid_field` and `storage_failure` are the command layer's own names
 * of two failures the admin listener puts on the wire as `invalid_request`
 * and `repository` (as observed on the real listener; the audit log shows
 * the command names in its `result` column). They are known here so that
 * a route passing the command name through is explained like its wire
 * twin instead of as an unknown code.
 */
export const KNOWN_API_ERROR_CODES = [
  'invalid_request',
  'invalid_field',
  'unsupported_media_type',
  'not_found',
  'slug_conflict',
  'reserved_slug',
  'invalid_url',
  'invalid_slug',
  'not_authorized',
  'unsupported',
  'busy',
  'repository',
  'storage_failure',
  'internal_error',
  'rate_limited',
  'not_authenticated',
  'csrf_failed',
  'network_error',
  'invalid_response',
  'http_error',
] as const;

/** One of {@link KNOWN_API_ERROR_CODES}. */
export type KnownApiErrorCode = (typeof KNOWN_API_ERROR_CODES)[number];

/**
 * Narrows a code to the known vocabulary.
 *
 * @param code Any `error.code`, e.g. one a newer server sent.
 * @returns `true` when the console knows the code.
 */
export function isKnownApiErrorCode(code: string): code is KnownApiErrorCode {
  return (KNOWN_API_ERROR_CODES as readonly string[]).includes(code);
}

/** A known code, or any other string the server may add later. */
export type ApiErrorCode = KnownApiErrorCode | (string & {});

/** Typed failure of an API call. Never contains request data. */
export class ApiError extends Error {
  /** HTTP status; `0` when no response was received. */
  readonly status: number;
  /** Envelope `error.code`, or a client-side fallback code. */
  readonly code: ApiErrorCode;
  /** Envelope `error.request_id` (or `X-Request-Id`), when present. */
  readonly requestId: string | undefined;
  /**
   * Whole seconds the server asked the client to wait (`Retry-After`, as the
   * admin listener sends it with `429 rate_limited`), when present.
   */
  readonly retryAfterSeconds: number | undefined;

  /**
   * @param status HTTP status, `0` for a transport failure.
   * @param code Error code.
   * @param message Human-readable message (server-provided or fallback).
   * @param requestId Correlation id, when the server supplied one.
   * @param retryAfterSeconds Seconds to wait before retrying, when the
   *   server said so.
   */
  constructor(
    status: number,
    code: ApiErrorCode,
    message: string,
    requestId?: string,
    retryAfterSeconds?: number,
  ) {
    super(message);
    this.name = 'ApiError';
    this.status = status;
    this.code = code;
    this.requestId = requestId;
    this.retryAfterSeconds = retryAfterSeconds;
  }
}

/**
 * Narrows an unknown thrown value to {@link ApiError}.
 *
 * @param error Any caught value.
 * @returns `true` when it is an `ApiError`.
 */
export function isApiError(error: unknown): error is ApiError {
  return error instanceof ApiError;
}

/** Query-string values; `undefined`/`null` entries are omitted. */
export type QueryParams = Record<
  string,
  string | number | boolean | null | undefined
>;

/** Per-request options. */
export interface ApiRequestOptions {
  /** Query-string parameters. Never put secrets here. */
  query?: QueryParams;
  /** Abort signal (React Query passes one to query functions). */
  signal?: AbortSignal;
  /**
   * Set to `false` to omit `X-CSRF-Token` on a mutating request. Only
   * `POST /auth/login` does this (it is exempt: there is no session yet).
   */
  csrf?: boolean;
  /**
   * Set to `false` to keep a `401` from invoking the unauthorized handler.
   * Used by the auth endpoints, where `401` is an expected answer that the
   * caller interprets itself.
   */
  reportUnauthorized?: boolean;
}

let csrfToken: string | null = null;
let unauthorizedHandler: (() => void) | null = null;

/**
 * Stores (or clears) the in-memory CSRF token. Only `authApi` calls this,
 * with the `csrf_token` of an `auth.me` / login response.
 *
 * @param token The token, or `null` to forget it.
 */
export function setCsrfToken(token: string | null): void {
  csrfToken = token;
}

/**
 * Whether a CSRF token is currently held. Exposes presence only, so callers
 * and tests never need to read the value.
 *
 * @returns `true` when a token is held.
 */
export function hasCsrfToken(): boolean {
  return csrfToken !== null;
}

/**
 * Registers the callback invoked when any API call answers `401`.
 *
 * @param handler The callback, or `null` to unregister.
 */
export function setUnauthorizedHandler(handler: (() => void) | null): void {
  unauthorizedHandler = handler;
}

/** Forgets the CSRF token and the unauthorized handler (test isolation). */
export function resetApiClient(): void {
  csrfToken = null;
  unauthorizedHandler = null;
}

function buildUrl(path: string, query: QueryParams | undefined): string {
  // Relative, single-slash paths only: the result is always same-origin and
  // always under API_BASE_PATH.
  if (
    !path.startsWith('/') ||
    path.startsWith('//') ||
    path.includes('\\') ||
    path.split(/[/?#]/).includes('..')
  ) {
    throw new Error('apiClient: path must be a relative API path');
  }
  const params = new URLSearchParams();
  if (query !== undefined) {
    for (const [key, value] of Object.entries(query)) {
      if (value !== undefined && value !== null) {
        params.append(key, String(value));
      }
    }
  }
  const search = params.toString();
  return `${API_BASE_PATH}${path}${search === '' ? '' : `?${search}`}`;
}

function fallbackCode(status: number): ApiErrorCode {
  switch (status) {
    case 401:
      return 'not_authenticated';
    case 403:
      return 'not_authorized';
    case 404:
      return 'not_found';
    case 415:
      return 'unsupported_media_type';
    case 429:
      return 'rate_limited';
    default:
      return 'http_error';
  }
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

async function readJson(response: Response): Promise<unknown> {
  const text = await response.text();
  if (text === '') {
    return undefined;
  }
  return JSON.parse(text) as unknown;
}

/**
 * Reads a `Retry-After` header in its delta-seconds form (what the admin
 * listener sends).
 *
 * @param value The header value, or `null` when absent.
 * @returns The whole seconds; `undefined` when absent, not a plain
 *   non-negative integer (an HTTP date included) or over one day.
 */
export function parseRetryAfter(value: string | null): number | undefined {
  if (value === null || !/^\d{1,5}$/.test(value.trim())) {
    return undefined;
  }
  const seconds = Number(value.trim());
  return seconds <= 86_400 ? seconds : undefined;
}

/**
 * Converts a non-2xx response into an {@link ApiError}, tolerating a missing
 * or malformed envelope.
 */
async function toApiError(response: Response): Promise<ApiError> {
  const status = response.status;
  let code: ApiErrorCode = fallbackCode(status);
  let message = `Request failed (HTTP ${String(status)})`;
  let requestId = response.headers.get('X-Request-Id') ?? undefined;

  try {
    const body = await readJson(response);
    const envelope = isRecord(body) ? body.error : undefined;
    if (isRecord(envelope)) {
      if (typeof envelope.code === 'string' && envelope.code !== '') {
        code = envelope.code;
      }
      if (typeof envelope.message === 'string' && envelope.message !== '') {
        message = envelope.message;
      }
      if (typeof envelope.request_id === 'string') {
        requestId = envelope.request_id;
      }
    }
  } catch {
    // Not JSON: keep the status-derived fallback.
  }
  return new ApiError(
    status,
    code,
    message,
    requestId,
    parseRetryAfter(response.headers.get('Retry-After')),
  );
}

/**
 * Issues one API request.
 *
 * @param method HTTP method.
 * @param path Path below `/admin/api/v1`, starting with `/`.
 * @param body JSON-serializable body for mutating methods.
 * @param options Per-request options.
 * @returns The parsed JSON body, or `undefined` for an empty/`204` response.
 *   The caller asserts the type; validate shapes that matter.
 * @throws Error (not an `ApiError`) when `path` is not a relative API path;
 *   no request is issued.
 * @throws ApiError on a non-2xx status (`status`/`code` from the envelope),
 *   a transport failure (`status 0`, `network_error`), or an unparsable
 *   success body (`invalid_response`). Rethrows `AbortError` untouched.
 */
async function request<T>(
  method: ApiMethod,
  path: string,
  body: unknown,
  options: ApiRequestOptions = {},
): Promise<T> {
  const headers: Record<string, string> = { Accept: 'application/json' };
  const init: RequestInit = {
    method,
    headers,
    credentials: 'same-origin',
    cache: 'no-store',
    signal: options.signal,
  };

  if (MUTATING_METHODS.has(method)) {
    headers['Content-Type'] = 'application/json';
    if (options.csrf !== false && csrfToken !== null) {
      headers[CSRF_HEADER] = csrfToken;
    }
    if (body !== undefined) {
      init.body = JSON.stringify(body);
    }
  }

  const url = buildUrl(path, options.query);
  let response: Response;
  try {
    response = await fetch(url, init);
  } catch (error) {
    // An aborted request is not a failure of the server. `signal.aborted` is
    // checked as well because the rejection is not always a `DOMException`
    // of this realm.
    if (
      options.signal?.aborted === true ||
      (error instanceof DOMException && error.name === 'AbortError')
    ) {
      throw error;
    }
    throw new ApiError(0, 'network_error', 'The server could not be reached');
  }

  if (!response.ok) {
    if (response.status === 401 && options.reportUnauthorized !== false) {
      unauthorizedHandler?.();
    }
    throw await toApiError(response);
  }

  if (response.status === 204) {
    return undefined as T;
  }
  try {
    return (await readJson(response)) as T;
  } catch {
    throw new ApiError(
      response.status,
      'invalid_response',
      'The server returned an unreadable response',
    );
  }
}

/**
 * Typed entry points. `T` is the caller's expectation of the JSON body.
 * Mutating methods always send `Content-Type: application/json` and, unless
 * `options.csrf === false`, the `X-CSRF-Token` header.
 */
export const apiClient = {
  /** `GET` - never sends a CSRF header or a body. */
  get: <T>(path: string, options?: ApiRequestOptions) =>
    request<T>('GET', path, undefined, options),
  /** `POST` with an optional JSON body. */
  post: <T>(path: string, body?: unknown, options?: ApiRequestOptions) =>
    request<T>('POST', path, body, options),
  /** `PUT` with an optional JSON body. */
  put: <T>(path: string, body?: unknown, options?: ApiRequestOptions) =>
    request<T>('PUT', path, body, options),
  /** `PATCH` with an optional JSON body. */
  patch: <T>(path: string, body?: unknown, options?: ApiRequestOptions) =>
    request<T>('PATCH', path, body, options),
  /** `DELETE` with an optional JSON body. */
  delete: <T>(path: string, body?: unknown, options?: ApiRequestOptions) =>
    request<T>('DELETE', path, body, options),
} as const;
