/**
 * Every `/admin/api/v1/*` route the backend's admin listener serves, as
 * `METHOD /path` below the API prefix, with the backend's `{name}` path
 * parameters (ADR 0004 §7).
 *
 * This is a checked-in copy of what the C++ sources declare:
 *
 *  - `src/admin/http/admin_router_builder.cpp` - the three `auth/*`
 *    transport endpoints;
 *  - `src/admin/http/admin_list_route.cpp` - the generic route -> command
 *    table (list, object, mutation and job routes);
 *  - `src/admin/http/admin_command_endpoints.cpp` - the two bespoke reads,
 *    `GET /audit-log` and `GET /exports/{id}`.
 *
 * `routeCoverage.test.ts` keeps it honest in both directions: it fails when
 * a route listed here has no MSW handler in `handlers.ts` (or a handler
 * mocks a route that is not listed), and - whenever the C++ sources are in
 * the checkout, which they are in the repository and in CI - it re-derives
 * the list from those files and fails on any difference. A backend route
 * added without updating this file and `handlers.ts` therefore fails
 * `npm run test`.
 */
export const ADMIN_API_ROUTES: readonly string[] = [
  // Transport auth (ADR 0004 §4).
  'POST /auth/login',
  'POST /auth/logout',
  'GET /auth/me',
  // URL pairs.
  'GET /url-pairs',
  'GET /url-pairs/{slug}',
  'PATCH /url-pairs/{slug}',
  // Analytics.
  'GET /analytics/overview',
  'GET /analytics/links',
  'GET /analytics/links/{slug}',
  'GET /analytics/links/{slug}/timeseries',
  'GET /analytics/links/{slug}/referrers',
  'GET /analytics/links/{slug}/visitors',
  'GET /analytics/links/{slug}/events',
  // Console users.
  'GET /console-users',
  'POST /console-users',
  'PATCH /console-users/{username}',
  'POST /console-users/{username}/reset-password',
  'POST /console-users/{username}/disable',
  'POST /console-users/{username}/enable',
  // Audit log.
  'GET /audit-log',
  // Identity explorer: visitor profiles, fingerprints, IPs.
  'GET /visitor-profiles',
  'GET /visitor-profiles/{id}',
  'GET /visitor-profiles/{id}/events',
  'GET /visitor-profiles/{id}/fingerprints',
  'GET /visitor-profiles/{id}/ips',
  'GET /fingerprints',
  'GET /fingerprints/{id}',
  'GET /fingerprints/{id}/events',
  'GET /fingerprints/{id}/ips',
  'GET /fingerprints/{id}/regenerations',
  'GET /ips',
  'GET /ips/{id}',
  'GET /ips/{id}/events',
  'GET /ips/{id}/fingerprints',
  'GET /ips/{id}/visitors',
  // Exports and settings.
  'POST /exports/analytics',
  'POST /exports/url-pairs',
  'POST /exports/redirect-events',
  'GET /exports/{id}',
  'GET /settings',
];
