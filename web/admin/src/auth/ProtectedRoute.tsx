import { Navigate } from '@tanstack/react-router';
import type { ReactNode } from 'react';

import { LOGIN_ROUTE } from '../app/paths';
import { SessionChecking, SessionError } from './SessionStatus';
import { useAuth } from './useAuth';

interface ProtectedRouteProps {
  children: ReactNode;
}

/**
 * Route guard for everything behind the login page.
 *
 * `checking` -> loader; `anonymous` -> redirect to `/admin/login`;
 * `authenticated` -> render; `error` -> retryable error panel. Because it
 * reacts to the live session state, a `401` in the middle of a session
 * (which flips the state to `anonymous`) redirects as well.
 *
 * This keeps the UI coherent; it does not protect data. The server rejects
 * every unauthenticated API request on its own.
 */
export function ProtectedRoute({ children }: ProtectedRouteProps) {
  const { status, refresh } = useAuth();

  switch (status) {
    case 'checking':
      return <SessionChecking />;
    case 'anonymous':
      return <Navigate to={LOGIN_ROUTE} replace />;
    case 'error':
      return <SessionError onRetry={() => void refresh()} />;
    case 'authenticated':
      return <>{children}</>;
  }
}
