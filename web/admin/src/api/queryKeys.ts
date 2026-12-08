import type { DateRangeState } from '../model/analytics';
import type { AdminFilters } from '../model/filters';
import type { PageRequest } from '../model/pagination';
import type { QueryParams } from './apiClient';

/**
 * React Query key convention of the console.
 *
 * A key is `[...scope, params]`:
 *  - `scope` names the resource and the kind of read, most general first,
 *    e.g. `['url-pairs', 'list']`, `['url-pairs', 'detail', slug]`,
 *    `['analytics', 'overview']`. Invalidating `['url-pairs']` therefore
 *    hits every query of that resource.
 *  - `params` is one plain object holding **everything** that changes the
 *    response: pagination, filters, the time-range selection and any
 *    endpoint-specific parameters.
 *
 * Keys hold only what is also sent in the URL: never a CSRF token, password
 * or other secret. A scope must not start with `auth`: only non-`auth`
 * queries are purged from the cache on logout / `401`.
 */

/** Leading, non-parameter part of a query key. */
export type QueryScope = readonly [string, ...string[]];

/**
 * Everything that affects a response.
 *
 * @typeParam TParams Endpoint-specific query parameters.
 */
export interface QueryKeyParams<TParams extends QueryParams = QueryParams> {
  /** Pagination and sorting. */
  page?: PageRequest;
  /** Shared filters. */
  filters?: AdminFilters;
  /**
   * Time-range **selection** (not the resolved timestamps): a rolling
   * preset keeps one stable key while "now" moves, and ordinary staleness
   * refreshes it.
   */
  range?: DateRangeState;
  /** Endpoint-specific query parameters. */
  params?: TParams;
}

/** A query key built by {@link buildQueryKey}. */
export type AdminQueryKey<TParams extends QueryParams = QueryParams> =
  readonly [...QueryScope, QueryKeyParams<TParams>];

/**
 * Builds a query key.
 *
 * @typeParam TParams Endpoint-specific query parameters.
 * @param scope Resource and kind of read, e.g. `['url-pairs', 'list']`.
 * @param params Everything that affects the response. Property order does
 *   not matter (React Query hashes keys with sorted properties) and
 *   `undefined` members are ignored.
 * @returns The key.
 * @throws Error when `scope` starts with `auth` (such a query would survive
 *   logout).
 */
export function buildQueryKey<TParams extends QueryParams = QueryParams>(
  scope: QueryScope,
  params: QueryKeyParams<TParams> = {},
): AdminQueryKey<TParams> {
  if (scope[0] === 'auth') {
    throw new Error("buildQueryKey: the 'auth' scope is reserved");
  }
  return [...scope, params];
}
