import { useQuery, useQueryClient } from '@tanstack/react-query';
import { useCallback, useEffect, useMemo, type ReactNode } from 'react';

import {
  isApiError,
  setCsrfToken,
  setUnauthorizedHandler,
} from '../api/apiClient';
import {
  AUTH_ME_QUERY_KEY,
  AUTH_ME_STALE_TIME_MS,
  fetchMe,
  login as loginRequest,
  logout as logoutRequest,
  type LoginCredentials,
} from '../api/authApi';
import {
  hasPermission as userHasPermission,
  type AuthUser,
  type UiPermission,
} from '../model/auth';
import {
  AuthContext,
  type AuthContextValue,
  type AuthStatus,
} from './authTypes';
import { clearSignOutNotice } from './signOutNotice';

interface AuthProviderProps {
  children: ReactNode;
}

/**
 * Owns the session state of the console.
 *
 * The state is the `['auth','me']` query and nothing else: it is loaded from
 * `GET /admin/api/v1/auth/me` on startup, lives in the in-memory query cache,
 * and is never mirrored into web storage. A `401` from any API call (reported
 * by `apiClient`) flips it to `anonymous`, which makes `ProtectedRoute`
 * navigate to the login page.
 *
 * Must be rendered inside a `QueryClientProvider`.
 */
export function AuthProvider({ children }: AuthProviderProps) {
  const queryClient = useQueryClient();

  /**
   * Forgets the session locally: CSRF token, identity, and every cached
   * response/mutation that belonged to it.
   */
  const purgeSessionData = useCallback(() => {
    const notAuthQuery = {
      predicate: (query: { queryKey: readonly unknown[] }) =>
        query.queryKey[0] !== AUTH_ME_QUERY_KEY[0],
    };
    void queryClient.cancelQueries(notAuthQuery);
    queryClient.removeQueries(notAuthQuery);
    queryClient.getMutationCache().clear();
  }, [queryClient]);

  const clearSession = useCallback(() => {
    setCsrfToken(null);
    queryClient.setQueryData<AuthUser | null>(AUTH_ME_QUERY_KEY, null);
    purgeSessionData();
  }, [purgeSessionData, queryClient]);

  useEffect(() => {
    setUnauthorizedHandler(clearSession);
    return () => {
      setUnauthorizedHandler(null);
    };
  }, [clearSession]);

  const query = useQuery({
    queryKey: AUTH_ME_QUERY_KEY,
    queryFn: ({ signal }) => fetchMe(signal),
    staleTime: AUTH_ME_STALE_TIME_MS,
    // Notice an expired session when the operator comes back to the tab.
    refetchOnWindowFocus: true,
    // No automatic retry: an unknown session state is shown at once with an
    // explicit "Try again", instead of a silent wait.
    retry: false,
  });

  const login = useCallback(
    async (credentials: LoginCredentials) => {
      const user = await loginRequest(credentials);
      // A new session: the reason the previous one ended is history.
      clearSignOutNotice();
      if (user !== null) {
        queryClient.setQueryData<AuthUser | null>(AUTH_ME_QUERY_KEY, user);
        return;
      }
      // Logged in, but the login body was not the identity payload: the
      // session (and CSRF token) must come from auth.me.
      await queryClient.fetchQuery({
        queryKey: AUTH_ME_QUERY_KEY,
        queryFn: ({ signal }) => fetchMe(signal),
        staleTime: 0,
      });
    },
    [queryClient],
  );

  const logout = useCallback(async () => {
    try {
      await logoutRequest();
    } catch (error) {
      if (!(isApiError(error) && error.status === 401)) {
        // The server did not confirm the logout, so the cookie may still be
        // valid. Do not pretend otherwise: re-read the truth (this also
        // refreshes a stale CSRF token) and let the caller report it.
        await queryClient.invalidateQueries({ queryKey: AUTH_ME_QUERY_KEY });
        throw error;
      }
      // 401: the session was already gone - same outcome as a logout.
    }
    clearSession();
  }, [clearSession, queryClient]);

  const refresh = useCallback(async () => {
    await queryClient.refetchQueries({ queryKey: AUTH_ME_QUERY_KEY });
  }, [queryClient]);

  const user = query.data ?? null;
  let status: AuthStatus;
  if (user !== null) {
    status = 'authenticated';
  } else if (query.data === null) {
    status = 'anonymous';
  } else if (query.isError) {
    status = 'error';
  } else {
    status = 'checking';
  }

  // `clearSession` runs while the page that made the request is still
  // mounted. If that page renders once more before the route guard has
  // replaced it (a state update of its own is enough - a "Refresh failed"
  // announcement, for instance), its query observers re-create the entries
  // that were just removed, and those would then outlive the session. So
  // purge again once the console IS anonymous: this effect runs after the
  // commit in which `ProtectedRoute` unmounted the page, when nothing is
  // left to bring an entry back.
  useEffect(() => {
    if (status === 'anonymous') {
      purgeSessionData();
    }
  }, [status, purgeSessionData]);

  const value = useMemo<AuthContextValue>(
    () => ({
      status,
      user,
      hasPermission: (permission: UiPermission) =>
        userHasPermission(user, permission),
      login,
      logout,
      refresh,
    }),
    [status, user, login, logout, refresh],
  );

  return <AuthContext.Provider value={value}>{children}</AuthContext.Provider>;
}
