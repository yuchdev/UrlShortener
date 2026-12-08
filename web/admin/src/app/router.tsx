import {
  createRootRoute,
  createRoute,
  createRouter,
  Outlet,
  redirect,
  retainSearchParams,
  type RouterHistory,
} from '@tanstack/react-router';

import { ProtectedRoute } from '../auth/ProtectedRoute';
import { AdminLayout } from '../components/layout/AdminLayout';
import { EmptyState } from '../components/ui/EmptyState';
import { ErrorState } from '../components/ui/ErrorState';
import { DATE_RANGE_SEARCH_KEYS } from '../model/analytics';
import { SEARCH_SERIALIZATION } from '../model/searchParams';
import { AnalyticsOverviewPage } from '../pages/AnalyticsOverviewPage';
import { AuditLogPage } from '../pages/AuditLogPage';
import { ConsoleUsersPage } from '../pages/ConsoleUsersPage';
import { DashboardPage } from '../pages/DashboardPage';
import { ExportsPage } from '../pages/ExportsPage';
import { FingerprintDetailPage } from '../pages/FingerprintDetailPage';
import { FingerprintsPage } from '../pages/FingerprintsPage';
import { IpAddressDetailPage } from '../pages/IpAddressDetailPage';
import { IpAddressesPage } from '../pages/IpAddressesPage';
import { LinkAnalyticsPage } from '../pages/LinkAnalyticsPage';
import { LinkDetailPage } from '../pages/LinkDetailPage';
import { LoginPage } from '../pages/LoginPage';
import { PlaceholderPage } from '../pages/PlaceholderPage';
import { SettingsPage } from '../pages/SettingsPage';
import { UrlPairsPage } from '../pages/UrlPairsPage';
import { VisitorProfileDetailPage } from '../pages/VisitorProfileDetailPage';
import { VisitorProfilesPage } from '../pages/VisitorProfilesPage';
import { DEFAULT_ROUTE } from './paths';

/** The SPA is served under `/admin` by the admin listener (ADR 0004 §1). */
export const ROUTER_BASE_PATH = '/admin';

export { DEFAULT_ROUTE };

const rootRoute = createRootRoute({
  component: Outlet,
});

/** `/admin` -> `/admin/dashboard`. */
const indexRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: '/',
  beforeLoad: () => {
    throw redirect({ to: DEFAULT_ROUTE });
  },
});

/**
 * `/admin/login` renders outside the layout chrome. The page itself sends an
 * already-authenticated user to the default route.
 */
const loginRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: '/login',
  component: LoginPage,
});

/**
 * Pathless layout route: everything below renders inside AdminLayout
 * (Sidebar + TopBar), behind the session guard: without a session the guard
 * redirects to `/admin/login` and no chrome or page is rendered.
 */
const shellRoute = createRoute({
  getParentRoute: () => rootRoute,
  id: 'shell',
  // The global time range (`range`, `from`, `to`, `bucket`, `tz`) follows
  // the operator from page to page; every other search param is per page.
  // Values are validated where they are read (`dateRangeCodec`).
  search: {
    middlewares: [
      retainSearchParams<Record<string, unknown>>([...DATE_RANGE_SEARCH_KEYS]),
    ],
  },
  component: () => (
    <ProtectedRoute>
      <AdminLayout />
    </ProtectedRoute>
  ),
});

const dashboardRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/dashboard',
  component: DashboardPage,
});

const settingsRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/settings',
  component: SettingsPage,
});

// Exports (Task 08.0). The page gates itself on `exports:create_aggregate`
// and offers raw redirect events only with `exports:create_raw`; UI hints -
// the export commands authorize every request and every result read.
const exportsRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/exports',
  component: ExportsPage,
});

const analyticsOverviewRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/analytics/overview',
  component: AnalyticsOverviewPage,
});

const urlPairsRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/url-pairs',
  component: UrlPairsPage,
});

// One link, by slug. The page validates the slug before asking the server.
const urlPairDetailRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/url-pairs/$slug',
  component: LinkDetailPage,
});

const linkAnalyticsRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/analytics/links',
  component: LinkAnalyticsPage,
});

// The same detail page, reached from the analytics list.
const linkAnalyticsDetailRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/analytics/links/$slug',
  component: LinkDetailPage,
});

// Identity explorer (Task 05.0): visitor profiles, fingerprints and coarse
// IP networks. Admin-only: every page gates itself on the admin hint
// (`AdminOnlyPage`), so a read-only deep link renders the not-available
// panel and sends nothing; the server refuses the routes regardless. A
// detail page validates `$id` against the surrogate grammar before any
// request. Nothing is preloaded (`defaultPreload: false` below).
const visitorProfilesRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/visitor-profiles',
  component: VisitorProfilesPage,
});

const visitorProfileDetailRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/visitor-profiles/$id',
  component: VisitorProfileDetailPage,
});

const fingerprintsRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/fingerprints',
  component: FingerprintsPage,
});

const fingerprintDetailRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/fingerprints/$id',
  component: FingerprintDetailPage,
});

const ipAddressesRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/ips',
  component: IpAddressesPage,
});

const ipAddressDetailRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/ips/$id',
  component: IpAddressDetailPage,
});

// Placeholder route for a page delivered by a later task, which replaces
// the placeholder component with the real page.

const referrersRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/referrers',
  component: () => <PlaceholderPage title="Referrers" />,
});

// Admin-only pages (Task 07.0). Each gates itself on the
// `console_users:manage` hint (`AdminOnlyPage`); a UI hint only - the
// `user.*` and `audit.list` commands require `manage_users` server-side
// whatever the SPA renders.
const consoleUsersRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/console-users',
  component: ConsoleUsersPage,
});

const auditLogRoute = createRoute({
  getParentRoute: () => shellRoute,
  path: '/audit-log',
  component: AuditLogPage,
});

export const routeTree = rootRoute.addChildren([
  indexRoute,
  loginRoute,
  shellRoute.addChildren([
    dashboardRoute,
    analyticsOverviewRoute,
    urlPairsRoute,
    urlPairDetailRoute,
    linkAnalyticsRoute,
    linkAnalyticsDetailRoute,
    visitorProfilesRoute,
    visitorProfileDetailRoute,
    fingerprintsRoute,
    fingerprintDetailRoute,
    ipAddressesRoute,
    ipAddressDetailRoute,
    referrersRoute,
    consoleUsersRoute,
    auditLogRoute,
    exportsRoute,
    settingsRoute,
  ]),
]);

function NotFound() {
  return (
    <div className="p-6">
      <EmptyState
        title="Page not found"
        description="The page you requested does not exist in the admin console."
      />
    </div>
  );
}

function RouteError({ error }: { error: unknown }) {
  return (
    <div className="p-6">
      <ErrorState
        title="Something went wrong"
        message={error instanceof Error ? error.message : undefined}
      />
    </div>
  );
}

/**
 * Creates the application router.
 *
 * @param history Optional history implementation. The real app uses the
 *   default browser history; tests pass `createMemoryHistory(...)` whose
 *   entries include the `/admin` basepath (e.g. `/admin/dashboard`).
 */
export function createAppRouter(history?: RouterHistory) {
  return createRouter({
    routeTree,
    basepath: ROUTER_BASE_PATH,
    history,
    // Search params stay flat strings; the query-state codecs type them.
    ...SEARCH_SERIALIZATION,
    defaultPreload: false,
    defaultNotFoundComponent: NotFound,
    defaultErrorComponent: RouteError,
  });
}

/** The application router type (registered below for typed links). */
export type AppRouter = ReturnType<typeof createAppRouter>;

declare module '@tanstack/react-router' {
  interface Register {
    router: AppRouter;
  }
}
