import { useContext } from 'react';

import { AuthContext, type AuthContextValue } from './authTypes';

/**
 * Session state and auth actions.
 *
 * @returns The current {@link AuthContextValue}.
 * @throws Error when called outside an `AuthProvider`.
 */
export function useAuth(): AuthContextValue {
  const value = useContext(AuthContext);
  if (value === null) {
    throw new Error('useAuth must be used inside an AuthProvider');
  }
  return value;
}
