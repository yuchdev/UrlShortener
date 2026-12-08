import { createContext } from 'react';

import type { LoginCredentials } from '../api/authApi';
import type { AuthUser, UiPermission } from '../model/auth';

/**
 * Session state derived from `GET /admin/api/v1/auth/me`:
 *  - `checking`: the first answer has not arrived yet;
 *  - `authenticated`: the server returned an identity;
 *  - `anonymous`: the server answered `401` (or the user logged out);
 *  - `error`: the session could not be determined (network/5xx/bad payload).
 */
export type AuthStatus = 'checking' | 'authenticated' | 'anonymous' | 'error';

/** Value exposed by `useAuth()`. */
export interface AuthContextValue {
  /** Current session state. */
  status: AuthStatus;
  /** The signed-in user; non-null exactly when `status === 'authenticated'`. */
  user: AuthUser | null;
  /**
   * UI hint: whether `permissions[]` includes `permission`. Never an
   * authorization decision - the backend enforces access on every request.
   */
  hasPermission: (permission: UiPermission) => boolean;
  /**
   * Signs in. Resolves once the session state is `authenticated`.
   * Rejects with an `ApiError` (`401` bad credentials, `429` throttled, ...).
   */
  login: (credentials: LoginCredentials) => Promise<void>;
  /**
   * Signs out and drops all cached server data. Rejects with an `ApiError`
   * when the server did not confirm the logout; the session state is then
   * re-read from the server instead of being assumed.
   */
  logout: () => Promise<void>;
  /** Re-reads the session from the server (retry after `error`). */
  refresh: () => Promise<void>;
}

/** Context behind `useAuth()`; `null` outside an `AuthProvider`. */
export const AuthContext = createContext<AuthContextValue | null>(null);
