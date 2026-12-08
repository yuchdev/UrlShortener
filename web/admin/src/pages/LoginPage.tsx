import { Navigate } from '@tanstack/react-router';

import { DEFAULT_ROUTE } from '../app/paths';
import { LoginForm } from '../auth/LoginForm';
import { SessionChecking, SessionError } from '../auth/SessionStatus';
import { SIGN_OUT_NOTICE_TEXT, useSignOutNotice } from '../auth/signOutNotice';
import { useAuth } from '../auth/useAuth';
import { Card } from '../components/ui/Card';

/**
 * `/admin/login`. Renders outside the layout chrome.
 *
 * An already-authenticated user (including one who has just signed in) is
 * sent to the fixed default route `/admin/dashboard`; there is no
 * caller-supplied return URL, so the page cannot be used as an open redirect.
 */
export function LoginPage() {
  const { status, refresh } = useAuth();
  // Set when a console-user action ended this user's own session.
  const notice = useSignOutNotice();

  if (status === 'checking') {
    return <SessionChecking />;
  }
  if (status === 'authenticated') {
    return <Navigate to={DEFAULT_ROUTE} replace />;
  }
  if (status === 'error') {
    return <SessionError onRetry={() => void refresh()} />;
  }

  return (
    <main className="flex min-h-full items-center justify-center p-4">
      <div className="w-full max-w-sm">
        <h1 className="mb-4 text-center text-xl font-semibold text-slate-900">
          URL Shortener Admin
        </h1>
        {notice !== null && (
          <p
            role="status"
            data-testid="sign-out-notice"
            className="mb-4 rounded-md border border-sky-200 bg-sky-50 px-3 py-2 text-sm text-sky-900"
          >
            {SIGN_OUT_NOTICE_TEXT[notice]}
          </p>
        )}
        <Card title="Sign in">
          <LoginForm />
        </Card>
      </div>
    </main>
  );
}
