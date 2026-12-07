import { useQueryClient } from '@tanstack/react-query';
import { useCallback, useEffect, useState, type ReactNode } from 'react';

import type { ApiError } from '../../api/apiClient';
import { AUTH_ME_QUERY_KEY } from '../../api/authApi';
import { useAuth } from '../../auth/useAuth';
import { Button } from '../ui/Button';
import { EmptyState } from '../ui/EmptyState';

/**
 * Tells whether a failure says "your role does not permit this" - as
 * opposed to the other `403`, `csrf_failed`, which is about the request.
 *
 * @param error A failure, or none.
 * @returns `true` for `403 not_authorized`.
 */
export function isAccessDenied(error: ApiError | null | undefined): boolean {
  return (
    error !== null &&
    error !== undefined &&
    error.status === 403 &&
    error.code === 'not_authorized'
  );
}

/**
 * Reports a read that the server refused for the viewer's role.
 *
 * @param error The latest failure of a page's read, if any.
 * @param onDenied Called once per refusal; see {@link AdminOnlyPage}.
 */
export function useReportDenied(
  error: ApiError | null | undefined,
  onDenied: () => void,
): void {
  const denied = isAccessDenied(error);
  useEffect(() => {
    if (denied) {
      onDenied();
    }
  }, [denied, onDenied]);
}

/** Props of {@link AdminOnlyPage}. */
export interface AdminOnlyPageProps {
  /** What the page manages, e.g. `console user management`. */
  area: string;
  /**
   * The page. It receives `onDenied`, to call when the server answers
   * `403 not_authorized` to any of its requests.
   */
  children: (onDenied: () => void) => ReactNode;
}

/**
 * Frame of the Admin-only pages (console users, audit log).
 *
 * The UI hint is `console_users:manage` - the permission `auth.me` lists
 * for the Admin role only - for both pages: the commands behind them
 * (`user.*`, `audit.list`) require `manage_users`. `audit_log:read` is
 * not consulted (the real `auth.me` lists it for the Admin role only, so
 * it would say the same). Without the hint the page body is never
 * mounted, so a read-only user who opens the address gets the
 * not-available panel and **no request is sent**.
 *
 * The server stays the authority. When it answers `403 not_authorized`
 * although the hint said otherwise (the viewer was demoted in another
 * session), the page body is unmounted, every cached response and pending
 * mutation of the console is dropped - a demoted user keeps nothing that
 * was read as an admin - and the session is re-read, which updates the
 * role, the navigation and this gate. A `401` is not handled here:
 * `apiClient` reports it and the route guard shows the login page.
 */
export function AdminOnlyPage({ area, children }: AdminOnlyPageProps) {
  const { status, hasPermission, refresh } = useAuth();
  const client = useQueryClient();
  const [denied, setDenied] = useState(false);
  const onDenied = useCallback(() => {
    setDenied(true);
  }, []);

  useEffect(() => {
    if (!denied) {
      return;
    }
    // Runs after the page body has unmounted: nothing refetches what is
    // removed here.
    const notSession = {
      predicate: (query: { queryKey: readonly unknown[] }) =>
        query.queryKey[0] !== AUTH_ME_QUERY_KEY[0],
    };
    void client.cancelQueries(notSession);
    client.removeQueries(notSession);
    client.getMutationCache().clear();
    void refresh();
  }, [denied, client, refresh]);

  if (status !== 'authenticated') {
    return null;
  }
  if (!hasPermission('console_users:manage')) {
    return (
      <EmptyState
        title="Not available"
        description={`Your role does not include ${area}.`}
      />
    );
  }
  if (denied) {
    return (
      <div role="alert">
      <EmptyState
        title="Not permitted"
        description={
          `The server refused this request: your account does not have ` +
          `admin access to ${area}. Data loaded earlier was cleared.`
        }
        action={
          <Button
            variant="secondary"
            onClick={() => {
              setDenied(false);
            }}
          >
            Check again
          </Button>
        }
      />
      </div>
    );
  }
  return <>{children(onDenied)}</>;
}
