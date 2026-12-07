import type { ReactNode } from 'react';

import type { UiPermission } from '../model/auth';
import { useAuth } from './useAuth';

interface PermissionGateProps {
  /** UI permission the current user's `permissions[]` must include. */
  permission: UiPermission;
  /** Rendered when the permission is held. */
  children: ReactNode;
  /** Rendered instead when it is not. Defaults to nothing. */
  fallback?: ReactNode;
}

/**
 * Hides controls the current user cannot use.
 *
 * **Not a security boundary** (plan.md C2): `permissions[]` is a role-derived
 * hint from `auth.me`. The backend authorizes every request regardless of
 * what the UI shows, and a hidden control is still refused server-side.
 */
export function PermissionGate({
  permission,
  children,
  fallback = null,
}: PermissionGateProps) {
  const { hasPermission } = useAuth();
  return <>{hasPermission(permission) ? children : fallback}</>;
}
