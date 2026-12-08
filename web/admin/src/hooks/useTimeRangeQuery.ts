import {
  keepPreviousData,
  useQuery,
  type UseQueryResult,
} from '@tanstack/react-query';

import type { ApiError, QueryParams } from '../api/apiClient';
import {
  fetchResource,
  toQueryParams,
  type SchemaLoader,
} from '../api/queryApi';
import { buildQueryKey, type QueryScope } from '../api/queryKeys';
import { resolveTimeRange, type DateRangeState } from '../model/analytics';
import type { AdminFilters } from '../model/filters';
import { retryRead } from './usePagedQuery';

/**
 * Options of {@link useTimeRangeQuery}.
 *
 * @typeParam TData The response body type.
 * @typeParam TParams Endpoint-specific query parameters.
 */
export interface UseTimeRangeQueryOptions<
  TData,
  TParams extends QueryParams = QueryParams,
> {
  /** Key scope, e.g. `['analytics', 'overview']`. Not `auth`. */
  scope: QueryScope;
  /** Path below `/admin/api/v1`, e.g. `/analytics/overview`. */
  path: string;
  /** Time-range selection, from `useDateRange().dateRange`. */
  dateRange: DateRangeState;
  /** Shared filters. */
  filters?: AdminFilters;
  /** Endpoint-specific query parameters. Never put secrets here. */
  params?: TParams;
  /** Development/test-only body schema (see `SchemaLoader`). */
  schema?: SchemaLoader<TData>;
  /** Structural body check that runs in every build (see `ReadOptions`). */
  guard?: (body: unknown) => body is TData;
  /** Set to `false` to hold the request back. Defaults to `true`. */
  enabled?: boolean;
  /** Overrides the console default of 30 seconds. */
  staleTime?: number;
}

/**
 * Reads a non-paged analytics aggregate (overview, time series) for the
 * selected time range.
 *
 * The query key is `[...scope, { range, filters, params }]` with the
 * **selection** as `range`; `from` / `to` (UTC epoch seconds), `bucket` and
 * `timezone` are resolved when the request is issued. While a changed range
 * loads, the previous result stays in `data` (`isPlaceholderData`). The
 * request is aborted when the key changes or the component unmounts.
 *
 * @typeParam TData The response body type.
 * @typeParam TParams Endpoint-specific query parameters.
 * @param options See {@link UseTimeRangeQueryOptions}.
 * @returns The React Query result; `error` is always an `ApiError`.
 */
export function useTimeRangeQuery<
  TData,
  TParams extends QueryParams = QueryParams,
>(
  options: UseTimeRangeQueryOptions<TData, TParams>,
): UseQueryResult<TData, ApiError> {
  const { scope, path, dateRange, filters, params, schema, guard } = options;

  return useQuery<TData, ApiError>({
    queryKey: buildQueryKey(scope, { range: dateRange, filters, params }),
    queryFn: ({ signal }) =>
      fetchResource<TData>(
        path,
        toQueryParams({
          range: resolveTimeRange(dateRange),
          filters,
          params,
        }),
        { signal, schema, guard },
      ),
    placeholderData: keepPreviousData,
    retry: retryRead,
    // Only set when given: an explicit `undefined` would mask the
    // console-wide defaults.
    ...(options.enabled === undefined ? {} : { enabled: options.enabled }),
    ...(options.staleTime === undefined
      ? {}
      : { staleTime: options.staleTime }),
  });
}
