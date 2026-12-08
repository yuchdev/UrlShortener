import type { AuthUser } from '../model/auth';
import { ApiError, apiClient, isApiError, setCsrfToken } from './apiClient';

/**
 * Transport auth endpoints of the admin listener (ADR 0004 §4).
 *
 * This is the only module that sees the `csrf_token` field: it hands the
 * token to `apiClient` and returns an {@link AuthUser} without it.
 */

/** React Query key of the session query (spec 03 constraint). */
export const AUTH_ME_QUERY_KEY = ['auth', 'me'] as const;

/** Stale time of the session query: 60 seconds (spec 03 constraint). */
export const AUTH_ME_STALE_TIME_MS = 60_000;

/** Body of `POST /auth/login`. */
export interface LoginCredentials {
  username: string;
  password: string;
}

/**
 * Validates the identity payload `{username, role, permissions[],
 * csrf_token}` and adopts its CSRF token.
 *
 * @param body Parsed JSON of an `auth.me` / login response.
 * @returns The user, or `null` when the payload does not have that shape
 *   (in which case the held CSRF token is left untouched).
 */
function adoptIdentity(body: unknown): AuthUser | null {
  if (typeof body !== 'object' || body === null) {
    return null;
  }
  const { username, role, permissions, csrf_token } = body as Record<
    string,
    unknown
  >;
  if (
    typeof username !== 'string' ||
    username === '' ||
    typeof role !== 'string' ||
    !Array.isArray(permissions) ||
    !permissions.every((entry) => typeof entry === 'string') ||
    typeof csrf_token !== 'string' ||
    csrf_token === ''
  ) {
    return null;
  }
  setCsrfToken(csrf_token);
  return { username, role, permissions: permissions as string[] };
}

/**
 * `GET /auth/me` - the single source of auth state.
 *
 * @param signal Optional abort signal.
 * @returns The signed-in user, or `null` when the server answers `401`
 *   (no/expired session); the CSRF token is cleared in that case.
 * @throws ApiError for any other failure, including a `200` whose body is
 *   not the identity payload (`invalid_response`) - the console fails closed
 *   rather than guess.
 */
export async function fetchMe(signal?: AbortSignal): Promise<AuthUser | null> {
  let body: unknown;
  try {
    body = await apiClient.get<unknown>('/auth/me', {
      signal,
      reportUnauthorized: false,
    });
  } catch (error) {
    if (isApiError(error) && error.status === 401) {
      setCsrfToken(null);
      return null;
    }
    throw error;
  }
  const user = adoptIdentity(body);
  if (user === null) {
    throw new ApiError(
      200,
      'invalid_response',
      'The server returned an unexpected session response',
    );
  }
  return user;
}

/**
 * `POST /auth/login` (CSRF-exempt; the server sets the `HttpOnly` cookie).
 *
 * @param credentials Username and password; sent in the JSON body only.
 * @returns The signed-in user when the `200` body is the identity payload;
 *   `null` when login succeeded but the body is not - the caller should then
 *   load `auth.me`.
 * @throws ApiError `401 not_authenticated` (generic bad credentials),
 *   `429 rate_limited` (throttled), or any other failure.
 */
export async function login(
  credentials: LoginCredentials,
): Promise<AuthUser | null> {
  const body = await apiClient.post<unknown>(
    '/auth/login',
    { username: credentials.username, password: credentials.password },
    { csrf: false, reportUnauthorized: false },
  );
  return adoptIdentity(body);
}

/**
 * `POST /auth/logout` with the CSRF header; the server revokes the session
 * and clears the cookie (`204`).
 *
 * @throws ApiError when the server does not confirm the logout. A `401`
 *   means the session was already gone.
 */
export async function logout(): Promise<void> {
  await apiClient.post<undefined>('/auth/logout', undefined, {
    reportUnauthorized: false,
  });
}
