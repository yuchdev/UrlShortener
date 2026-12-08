import { existsSync, readFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import { HttpHandler, matchRequestUrl } from 'msw';
import { describe, expect, it } from 'vitest';

import { API_BASE_PATH } from '../../app/config';
import { ADMIN_API_ROUTES } from './adminRoutes';
import { handlers } from './handlers';

/**
 * Route coverage of the MSW mock (Task 09.0/01): `handlers.ts` must mock
 * every `/admin/api/v1/*` route the backend serves, and nothing else.
 *
 * Two links make the chain:
 *
 *  1. `ADMIN_API_ROUTES` (the checked-in list) <-> `handlers.ts`;
 *  2. `ADMIN_API_ROUTES` <-> the C++ sources under `src/admin/http/`,
 *     re-read on every run when they are in the checkout.
 *
 * So a route added to the backend without a mock fails here twice over:
 * first as a difference to the C++ sources and, once listed, as a route
 * without a handler.
 */

/** `src/admin/http/` of the repository this package is checked out in. */
const BACKEND_HTTP_DIR = resolve(
  dirname(fileURLToPath(import.meta.url)),
  '../../../../../src/admin/http',
);
const BACKEND_PRESENT = existsSync(
  join(BACKEND_HTTP_DIR, 'admin_list_route.cpp'),
);

/** A value for each path parameter the backend's templates use. */
const SAMPLE_VALUES: Record<string, string> = {
  slug: 'sample-slug',
  username: 'sample-user',
  // `GET /exports/{id}` only accepts a job id (`j-<digits>`).
  id: 'j-1',
};

/** `METHOD /path/{param}` of an MSW handler below the API prefix. */
function routeOf(handler: HttpHandler): string | null {
  const { method, path } = handler.info;
  const prefix = `*${API_BASE_PATH}`;
  if (
    typeof method !== 'string' ||
    typeof path !== 'string' ||
    !path.startsWith(`${prefix}/`)
  ) {
    return null;
  }
  const tail = path.slice(prefix.length).replace(/:(\w+)/g, '{$1}');
  return `${method.toUpperCase()} ${tail}`;
}

const httpHandlers = handlers.filter(
  (handler): handler is HttpHandler => handler instanceof HttpHandler,
);

/** The handler MSW would pick for a request (the first that matches). */
function firstMatch(method: string, url: string): HttpHandler | undefined {
  return httpHandlers.find((handler) => {
    const { method: handled, path } = handler.info;
    return (
      typeof handled === 'string' &&
      typeof path === 'string' &&
      handled.toUpperCase() === method &&
      matchRequestUrl(new URL(url), path).matches
    );
  });
}

function readBackend(name: string): string {
  return readFileSync(join(BACKEND_HTTP_DIR, name), 'utf8');
}

/** Drops the API prefix of a backend path; fails on any other path. */
function belowPrefix(path: string): string {
  if (!path.startsWith(`${API_BASE_PATH}/`)) {
    throw new Error(`backend route outside ${API_BASE_PATH}: ${path}`);
  }
  return path.slice(API_BASE_PATH.length);
}

/**
 * The generic route table of `admin_list_route.cpp`: every
 * `route.method = ...verb::X;` followed by its `route.path = ...;`. A path
 * is a string literal, or a literal prefix plus the `relation` variable of
 * the enclosing `for (const char* relation : {...})`. Any other expression
 * fails the test, so the parser cannot silently skip a route.
 */
function routesOfListRouteTable(source: string): string[] {
  const routes: string[] = [];
  const statement =
    /route\.method\s*=\s*boost::beast::http::verb::(\w+)\s*;\s*route\.path\s*=\s*([^;]+);/g;
  const literal = /^"([^"]+)"$/;
  const withRelation = /^std::string\("([^"]+)"\)\s*\+\s*relation$/;
  const relationLoop = /for\s*\(const char\*\s*relation\s*:\s*\{([^}]*)\}\)/g;

  for (const match of source.matchAll(statement)) {
    const method = (match[1] ?? '').toUpperCase();
    const expression = (match[2] ?? '').trim().replace(/\s+/g, ' ');
    const plain = literal.exec(expression);
    if (plain !== null) {
      routes.push(`${method} ${belowPrefix(plain[1] ?? '')}`);
      continue;
    }
    const prefixed = withRelation.exec(expression);
    const loops = [...source.slice(0, match.index).matchAll(relationLoop)];
    const loop = loops[loops.length - 1];
    if (prefixed === null || loop === undefined) {
      throw new Error(
        `admin_list_route.cpp: unrecognised route.path expression ` +
          `"${expression}" - teach routeCoverage.test.ts to read it`,
      );
    }
    for (const relation of (loop[1] ?? '').matchAll(/"([^"]+)"/g)) {
      routes.push(
        `${method} ${belowPrefix(`${prefixed[1] ?? ''}${relation[1] ?? ''}`)}`,
      );
    }
  }
  // Every `route.path` assignment must have been read as part of a
  // method + path pair.
  const assignments = source.match(/route\.path\s*=/g) ?? [];
  const pairs = [...source.matchAll(statement)];
  if (assignments.length !== pairs.length) {
    throw new Error(
      'admin_list_route.cpp: a route.path is not directly preceded by its ' +
        'route.method - teach routeCoverage.test.ts to read it',
    );
  }
  return routes;
}

/** The `auth/*` endpoints `AdminRouter::dispatch` matches by hand. */
function routesOfRouter(source: string): string[] {
  const check =
    /verb::(\w+)\s*&&\s*path\s*==\s*"(\/admin\/api\/v1\/[^"]+)"/g;
  return [...source.matchAll(check)].map(
    (match) =>
      `${(match[1] ?? '').toUpperCase()} ${belowPrefix(match[2] ?? '')}`,
  );
}

/** The two bespoke reads of `admin_command_endpoints.cpp` (both `GET`). */
function bespokeRoutes(source: string): string[] {
  const constant = (name: string): string => {
    const found = new RegExp(`${name}\\s*=\\s*"([^"]+)"`).exec(source);
    if (found === null) {
      throw new Error(
        `admin_command_endpoints.cpp: ${name} not found - the bespoke ` +
          'routes moved; update routeCoverage.test.ts',
      );
    }
    return belowPrefix(found[1] ?? '');
  };
  // Any further bespoke path constant must be added here (and listed).
  const constants = source.match(/constexpr const char\* k_\w+\s*=\s*"\/admin\/api\/v1\//g);
  if ((constants ?? []).length !== 2) {
    throw new Error(
      'admin_command_endpoints.cpp: expected exactly two bespoke path ' +
        'constants (k_audit_log_path, k_exports_prefix)',
    );
  }
  return [
    `GET ${constant('k_audit_log_path')}`,
    `GET ${constant('k_exports_prefix')}{id}`,
  ];
}

describe('MSW route coverage', () => {
  it('lists every route once', () => {
    expect(ADMIN_API_ROUTES.length).toBeGreaterThan(0);
    expect(new Set(ADMIN_API_ROUTES).size).toBe(ADMIN_API_ROUTES.length);
  });

  it.each(ADMIN_API_ROUTES)('%s has its own handler', (route) => {
    const [method = '', template = ''] = route.split(' ');
    const path = template.replace(/\{(\w+)\}/g, (_, name: string) => {
      const value = SAMPLE_VALUES[name];
      if (value === undefined) {
        throw new Error(`no sample value for path parameter {${name}}`);
      }
      return value;
    });

    const handler = firstMatch(
      method,
      `http://localhost${API_BASE_PATH}${path}`,
    );
    expect(handler, `no MSW handler for ${route}`).toBeDefined();
    // The handler that answers is the one written for this route, not a
    // broader one registered before it.
    expect(handler === undefined ? null : routeOf(handler)).toBe(route);
  });

  it('mocks no route the backend does not serve', () => {
    const mocked = httpHandlers.map(routeOf);
    // Every default handler is a plain method + path under the API prefix.
    expect(mocked).not.toContain(null);
    expect(httpHandlers).toHaveLength(handlers.length);
    expect([...mocked].sort()).toEqual([...ADMIN_API_ROUTES].sort());
  });
});

describe('the route list and the backend sources', () => {
  it('finds the C++ sources (always, in CI)', () => {
    // Outside CI the package may be used on its own; in CI a missing
    // backend tree would switch the drift check below off unnoticed.
    if (process.env.CI !== undefined) {
      expect(BACKEND_PRESENT, `${BACKEND_HTTP_DIR} is missing`).toBe(true);
    }
  });

  it.skipIf(!BACKEND_PRESENT)(
    'ADMIN_API_ROUTES is exactly what src/admin/http/ declares',
    () => {
      const declared = [
        ...routesOfRouter(readBackend('admin_router_builder.cpp')),
        ...routesOfListRouteTable(readBackend('admin_list_route.cpp')),
        ...bespokeRoutes(readBackend('admin_command_endpoints.cpp')),
      ];
      expect(new Set(declared).size).toBe(declared.length);
      expect([...declared].sort()).toEqual([...ADMIN_API_ROUTES].sort());
    },
  );

  it.skipIf(!BACKEND_PRESENT)(
    'covers every API route of the documentation registry',
    () => {
      // `AdminRouteRegistry::routes()` feeds the generated docs; it may lag
      // behind the route table, but must never name a route that is not
      // served (and therefore not listed here).
      const entry = /\{"(\w+)",\s*"(\/admin\/api\/v1\/[^"]+)"/g;
      const registered = [
        ...readBackend('admin_route_registry.cpp').matchAll(entry),
      ].map((match) => `${match[1] ?? ''} ${belowPrefix(match[2] ?? '')}`);
      expect(registered.length).toBeGreaterThan(0);
      expect(
        registered.filter((route) => !ADMIN_API_ROUTES.includes(route)),
      ).toEqual([]);
    },
  );
});
