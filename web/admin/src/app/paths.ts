/**
 * Router paths (relative to the `/admin` basepath) that non-router modules
 * need. Kept apart from `router.tsx` so pages and guards can reference them
 * without importing the route tree (which imports those pages).
 */

/** Default landing route, and the fixed post-login target. */
export const DEFAULT_ROUTE = '/dashboard';

/** Login page; the only route reachable without a session. */
export const LOGIN_ROUTE = '/login';
