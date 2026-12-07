/**
 * Auth domain model of the admin console (ADR 0004 §4, §5).
 *
 * Everything here describes **UI hints**. The backend authorizes every
 * request on its own (registry `Permission` via `AccessGuard`); nothing in
 * this module is a security boundary.
 */

/** Role names emitted by the admin API (`ControlSet::Admin` / `::User`). */
export const ADMIN_ROLES = ['admin', 'read-only'] as const;

/** A role known to this build of the console. */
export type AdminRole = (typeof ADMIN_ROLES)[number];

/**
 * UI-facing permission names carried by `auth.me` `permissions[]`
 * (ADR 0004 §5 mapping table). `ips:read_full` and `settings:write` were
 * dropped by the ADR and are intentionally absent.
 */
export const UI_PERMISSIONS = [
  'analytics:read',
  'url_pairs:read',
  'visitor_profiles:read',
  'fingerprints:read',
  'ips:read',
  'audit_log:read',
  'settings:read',
  'exports:create_aggregate',
  'url_pairs:write',
  'exports:create_raw',
  'console_users:manage',
] as const;

/** A UI permission name known to this build of the console. */
export type UiPermission = (typeof UI_PERMISSIONS)[number];

/**
 * The signed-in console user as the SPA holds it.
 *
 * Deliberately has no CSRF token field: the token from `auth.me` is handed
 * straight to `apiClient` and kept out of the query cache.
 */
export interface AuthUser {
  /** Login name; display only. */
  username: string;
  /**
   * Role string exactly as the server sent it. Normally an {@link AdminRole};
   * an unknown value is kept verbatim and simply matches no role check.
   */
  role: string;
  /** Role-derived UI permission hints, exactly as the server sent them. */
  permissions: readonly string[];
}

/**
 * Whether the user's `permissions[]` hint includes `permission`.
 *
 * @param user The signed-in user, or `null`/`undefined` when there is none.
 * @param permission The UI permission to look for.
 * @returns `false` when there is no user or the permission is absent.
 */
export function hasPermission(
  user: AuthUser | null | undefined,
  permission: UiPermission,
): boolean {
  return user?.permissions.includes(permission) ?? false;
}

const ROLE_LABELS: Record<AdminRole, string> = {
  admin: 'Admin',
  'read-only': 'Read-only',
};

/**
 * Human-readable role badge text.
 *
 * @param role Role string from the server.
 * @returns The label for a known role, otherwise the raw string.
 */
export function roleLabel(role: string): string {
  return (ROLE_LABELS as Record<string, string | undefined>)[role] ?? role;
}
