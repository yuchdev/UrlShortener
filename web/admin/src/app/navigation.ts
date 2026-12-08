import type { UiPermission } from '../model/auth';

/**
 * Main navigation structure for the milestone's pages (spec 01 req. 5).
 *
 * `to` values are router paths relative to the `/admin` basepath.
 * `permission` is the UI permission (ADR 0004 §5) whose presence in the
 * `auth.me` `permissions[]` hint makes the item visible - e.g. the read-only
 * role lacks `console_users:manage`, so "Console Users" is hidden for it.
 * Hiding an item is a convenience only; the backend authorizes each request.
 */
export const NAV_ITEMS = [
  { label: 'Dashboard', to: '/dashboard', permission: 'analytics:read' },
  {
    label: 'Analytics Overview',
    to: '/analytics/overview',
    permission: 'analytics:read',
  },
  { label: 'URL Pairs', to: '/url-pairs', permission: 'url_pairs:read' },
  // Identity explorer: Admin-only (ADR 0004 §5, amended for Task 05.0). The
  // items follow the admin hint `console_users:manage`, like the pages'
  // gate (`AdminOnlyPage`), and deliberately not `visitor_profiles:read` /
  // `fingerprints:read` / `ips:read`. The real `auth.me` lists those three
  // for the Admin role only (since Task 07.0/02), so either hint hides the
  // items from a read-only user; one hint for every Admin-only page keeps
  // the navigation and the pages' gate from disagreeing.
  {
    label: 'Visitor Profiles',
    to: '/visitor-profiles',
    permission: 'console_users:manage',
  },
  {
    label: 'Fingerprints',
    to: '/fingerprints',
    permission: 'console_users:manage',
  },
  { label: 'IP Addresses', to: '/ips', permission: 'console_users:manage' },
  { label: 'Referrers', to: '/referrers', permission: 'analytics:read' },
  {
    label: 'Console Users',
    to: '/console-users',
    permission: 'console_users:manage',
  },
  // Admin-only (ADR 0004 §8, amended for Task 07.0): `audit.list` requires
  // `manage_users`, so the item follows the same hint as Console Users
  // (`audit_log:read` is, like it, listed for the Admin role only).
  {
    label: 'Audit Log',
    to: '/audit-log',
    permission: 'console_users:manage',
  },
  // Both roles hold `exports:create_aggregate`; the raw redirect-event
  // export inside the page follows `exports:create_raw` (Admin only).
  { label: 'Exports', to: '/exports', permission: 'exports:create_aggregate' },
  { label: 'Settings', to: '/settings', permission: 'settings:read' },
] as const satisfies readonly {
  label: string;
  to: string;
  permission: UiPermission;
}[];

/** One entry of the main navigation. */
export type NavItem = (typeof NAV_ITEMS)[number];
