import { http, HttpResponse } from 'msw';

import { API_BASE_PATH } from '../../app/config';
import {
  IDENTITY_API_PATHS,
  IDENTITY_KINDS,
  RELATIONS_BY_KIND,
} from '../../model/identity';
import { analyticsOverviewResponse } from './analyticsOverview';
import { auditLogResponse } from './auditLog';
import {
  exportJobResponse,
  exportSubmitResponse,
  settingsResponse,
} from './exports';
import {
  identityListResponse,
  identityRecordResponse,
  identityRelatedResponse,
} from './identity';
import {
  consoleUserMutationResponse,
  consoleUsersResponse,
} from './consoleUsers';
import {
  apiErrorResponse,
  hasJsonContentType,
  identityResponse,
  MOCK_PASSPHRASE,
  mockBackend,
  rejectUnlessAuthorized,
  unsupportedMediaTypeResponse,
} from './mockBackend';
import {
  linkAnalyticsListResponse,
  linkEventsResponse,
  linkReferrersResponse,
  linkSummaryResponse,
  linkTimeseriesResponse,
  linkVisitorsResponse,
} from './linkAnalytics';
import {
  urlPairDetailResponse,
  urlPairPatchResponse,
  urlPairsResponse,
} from './urlPairs';

/** A `{slug}` path parameter as MSW decoded it (once). */
function slugOf(params: Record<string, unknown>): string {
  return typeof params.slug === 'string' ? params.slug : '';
}

/** An `{id}` path parameter as MSW decoded it (once). */
function idOf(params: Record<string, unknown>): string {
  return typeof params.id === 'string' ? params.id : '';
}

/** A `{username}` path parameter as MSW decoded it (once). */
function nameOf(params: Record<string, unknown>): string {
  return typeof params.username === 'string' ? params.username : '';
}

/**
 * Builds an MSW path matcher for an admin API path on any origin.
 *
 * @param path Path below `/admin/api/v1`, starting with `/`.
 */
export function apiPath(path: string): string {
  return `*${API_BASE_PATH}${path}`;
}

/**
 * Default handlers: the three transport auth endpoints, shaped per
 * ADR 0004 §2/§4/§7. Feature tasks append their own handlers (guarded with
 * `rejectUnlessAuthorized`) or override per test with `server.use(...)`.
 */
export const handlers = [
  // GET /auth/me -> 200 {username, role, permissions[], csrf_token} | 401
  http.get(apiPath('/auth/me'), ({ request }) => {
    mockBackend.record(request);
    const session = mockBackend.session;
    if (session === null) {
      return apiErrorResponse(401, 'not_authenticated', 'not authenticated');
    }
    return identityResponse(session);
  }),

  // POST /auth/login {username, password} -> 200 identity | 401 | 415 | 429.
  // CSRF-exempt. Failures are indistinguishable: unknown user, wrong
  // password, an over-long username and an unparsable body all give the same
  // fixed 401 (as captured from the real listener).
  // The real session cookie is `admin_session=<64 hex>; HttpOnly;
  // SameSite=Strict; Path=/admin; Max-Age=<absolute lifetime>`; the mock
  // keeps the session in `mockBackend` instead.
  http.post(apiPath('/auth/login'), async ({ request }) => {
    mockBackend.record(request);
    if (!hasJsonContentType(request)) {
      return unsupportedMediaTypeResponse();
    }
    if (mockBackend.loginThrottled) {
      return apiErrorResponse(429, 'rate_limited', 'too many requests');
    }
    const body: unknown = await request.json().catch(() => null);
    const fields = (
      typeof body === 'object' && body !== null ? body : {}
    ) as Record<string, unknown>;
    const account =
      typeof fields.username === 'string'
        ? mockBackend.findAccount(fields.username)
        : undefined;
    if (account === undefined || fields.password !== MOCK_PASSPHRASE) {
      return apiErrorResponse(401, 'not_authenticated', 'invalid credentials');
    }
    mockBackend.signIn(account);
    return identityResponse(account);
  }),

  // POST /auth/logout -> 204 (empty body); requires the session, a JSON
  // content type (a request body is optional) and X-CSRF-Token.
  http.post(apiPath('/auth/logout'), ({ request }) => {
    mockBackend.record(request);
    const rejection = rejectUnlessAuthorized(request);
    if (rejection !== null) {
      return rejection;
    }
    mockBackend.expireSession();
    return new HttpResponse(null, { status: 204 });
  }),

  // GET /url-pairs -> `link.list` behind the ruled list envelope
  // {items,total,page,page_size} (plan.md C3). See ./urlPairs.ts.
  http.get(apiPath('/url-pairs'), ({ request }) => {
    mockBackend.record(request);
    return urlPairsResponse(request);
  }),

  // GET|PATCH /url-pairs/{slug} -> `link.get` / `link.update` (Task 04.0).
  http.get(apiPath('/url-pairs/:slug'), ({ request, params }) => {
    mockBackend.record(request);
    return urlPairDetailResponse(request, slugOf(params));
  }),
  http.patch(apiPath('/url-pairs/:slug'), ({ request, params }) => {
    mockBackend.record(request);
    return urlPairPatchResponse(request, slugOf(params));
  }),

  // Per-link analytics (Task 04.0, built from the spec): ./linkAnalytics.ts.
  http.get(apiPath('/analytics/links'), ({ request }) => {
    mockBackend.record(request);
    return linkAnalyticsListResponse(request);
  }),
  http.get(apiPath('/analytics/links/:slug'), ({ request, params }) => {
    mockBackend.record(request);
    return linkSummaryResponse(request, slugOf(params));
  }),
  http.get(
    apiPath('/analytics/links/:slug/timeseries'),
    ({ request, params }) => {
      mockBackend.record(request);
      return linkTimeseriesResponse(request, slugOf(params));
    },
  ),
  http.get(
    apiPath('/analytics/links/:slug/referrers'),
    ({ request, params }) => {
      mockBackend.record(request);
      return linkReferrersResponse(request, slugOf(params));
    },
  ),
  http.get(
    apiPath('/analytics/links/:slug/visitors'),
    ({ request, params }) => {
      mockBackend.record(request);
      return linkVisitorsResponse(request, slugOf(params));
    },
  ),
  http.get(apiPath('/analytics/links/:slug/events'), ({ request, params }) => {
    mockBackend.record(request);
    return linkEventsResponse(request, slugOf(params));
  }),

  // Console users (Task 07.0, built from the spec): ./consoleUsers.ts.
  http.get(apiPath('/console-users'), ({ request }) => {
    mockBackend.record(request);
    return consoleUsersResponse(request);
  }),
  http.post(apiPath('/console-users'), ({ request }) => {
    mockBackend.record(request);
    return consoleUserMutationResponse(request, 'create', '');
  }),
  http.patch(apiPath('/console-users/:username'), ({ request, params }) => {
    mockBackend.record(request);
    return consoleUserMutationResponse(request, 'set_role', nameOf(params));
  }),
  http.post(
    apiPath('/console-users/:username/reset-password'),
    ({ request, params }) => {
      mockBackend.record(request);
      return consoleUserMutationResponse(
        request,
        'reset_password',
        nameOf(params),
      );
    },
  ),
  http.post(
    apiPath('/console-users/:username/disable'),
    ({ request, params }) => {
      mockBackend.record(request);
      return consoleUserMutationResponse(request, 'disable', nameOf(params));
    },
  ),
  http.post(
    apiPath('/console-users/:username/enable'),
    ({ request, params }) => {
      mockBackend.record(request);
      return consoleUserMutationResponse(request, 'enable', nameOf(params));
    },
  ),

  // Audit log (Task 07.0, built from the spec): ./auditLog.ts.
  http.get(apiPath('/audit-log'), ({ request }) => {
    mockBackend.record(request);
    return auditLogResponse(request);
  }),

  // GET /analytics/overview -> `analytics.overview` (ADR 0004 §6),
  // reconciled against the real listener: see ./analyticsOverview.ts.
  http.get(apiPath('/analytics/overview'), ({ request }) => {
    mockBackend.record(request);
    return analyticsOverviewResponse(request);
  }),

  // Identity explorer (Task 05.0, built from the spec): ./identity.ts.
  // One list, one object and three fixed relation routes per collection.
  ...IDENTITY_KINDS.flatMap((kind) => {
    const base = IDENTITY_API_PATHS[kind];
    return [
      http.get(apiPath(base), ({ request }) => {
        mockBackend.record(request);
        return identityListResponse(request, kind);
      }),
      http.get(apiPath(`${base}/:id`), ({ request, params }) => {
        mockBackend.record(request);
        return identityRecordResponse(request, kind, idOf(params));
      }),
      ...RELATIONS_BY_KIND[kind].map((relation) =>
        http.get(apiPath(`${base}/:id/${relation}`), ({ request, params }) => {
          mockBackend.record(request);
          return identityRelatedResponse(request, kind, idOf(params), relation);
        }),
      ),
    ];
  }),

  // Exports and settings (Task 08.0): ./exports.ts.
  http.post(apiPath('/exports/analytics'), ({ request }) => {
    mockBackend.record(request);
    return exportSubmitResponse(request, 'analytics');
  }),
  http.post(apiPath('/exports/url-pairs'), ({ request }) => {
    mockBackend.record(request);
    return exportSubmitResponse(request, 'url-pairs');
  }),
  http.post(apiPath('/exports/redirect-events'), ({ request }) => {
    mockBackend.record(request);
    return exportSubmitResponse(request, 'redirect-events');
  }),
  http.get(apiPath('/exports/:id'), ({ request, params }) => {
    mockBackend.record(request);
    return exportJobResponse(request, idOf(params));
  }),
  http.get(apiPath('/settings'), ({ request }) => {
    mockBackend.record(request);
    return settingsResponse(request);
  }),
];
