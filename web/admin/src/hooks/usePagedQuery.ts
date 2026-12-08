import {
  keepPreviousData,
  useQuery,
  type UseQueryResult,
} from '@tanstack/react-query';

import type { ApiError, QueryParams } from '../api/apiClient';
import {
  fetchPage,
  isRetryableApiError,
  toQueryParams,
  type SchemaLoader,
} from '../api/queryApi';
import { buildQueryKey, type QueryScope } from '../api/queryKeys';
import { resolveTimeRange, type DateRangeState } from '../model/analytics';
import type { AdminFilters } from '../model/filters';
import type { PageRequest, PageResponse } from '../model/pagination';

/**
 * Retry policy of every read hook: one retry, and only when repeating the
 * request can help (transport failure or `5xx`). A `4xx` such as
 * `invalid_request`, `not_found` or `rate_limited` is reported at once.
 *
 * @param failureCount Failures so far.
 * @param error The latest failure.
 * @returns Whether to try again.
 */
export function retryRead(failureCount: number, error: ApiError): boolean {
  return failureCount < 1 && isRetryableApiError(error);
}

/**
 * Options of {@link usePagedQuery}.
 *
 * @typeParam TItem The item type of the list.
 * @typeParam TParams Endpoint-specific query parameters.
 */
export interface UsePagedQueryOptions<
  TItem,
  TParams extends QueryParams = QueryParams,
> {
  /** Key scope, e.g. `['url-pairs', 'list']`. Must not start with `auth`. */
  scope: QueryScope;
  /** Path below `/admin/api/v1`, e.g. `/url-pairs`. */
  path: string;
  /** Pagination, from `usePagination().pageRequest`. */
  page: PageRequest;
  /** Filters, from `useFilters().filters`. */
  filters?: AdminFilters;
  /** Time-range selection, from `useDateRange().dateRange`. */
  dateRange?: DateRangeState;
  /** Endpoint-specific query parameters. Never put secrets here. */
  params?: TParams;
  /** Development/test-only item schema (see `SchemaLoader`). */
  itemSchema?: SchemaLoader<TItem>;
  /** Set to `false` to hold the request back. Defaults to `true`. */
  enabled?: boolean;
  /** Overrides the console default of 30 seconds. */
  staleTime?: number;
}

/**
 * Reads one page of an admin list. The reference pattern for every list in
 * tasks 03.0-08.0:
 *
 * ```ts
 * const URL_PAIR_PAGINATION = {
 *   sortFields: LINK_SORT_FIELDS,
 *   defaultSortBy: 'created_at',
 * } as const;
 *
 * export function useUrlPairs() {
 *   const { pageRequest } = usePagination(URL_PAIR_PAGINATION);
 *   const { filters } = useFilters(['status', 'tag', 'campaign', 'q']);
 *   return usePagedQuery<UrlPair>({
 *     scope: ['url-pairs', 'list'],
 *     path: '/url-pairs',
 *     page: pageRequest,
 *     filters,
 *   });
 * }
 * ```
 *
 * The query key is `[...scope, { page, filters, range, params }]`: it holds
 * everything that changes the response and nothing else. While the next
 * page (or a changed filter) loads, the previous page stays in `data` with
 * `isPlaceholderData === true`, so a table does not flash empty. The
 * in-flight request is aborted when the key changes or the component
 * unmounts. The cache entry is dropped on logout / `401` like every
 * non-`auth` query.
 *
 * @typeParam TItem The item type of the list.
 * @typeParam TParams Endpoint-specific query parameters.
 * @param options See {@link UsePagedQueryOptions}.
 * @returns The React Query result; `error` is always an `ApiError` (map it
 *   with `describeApiError`).
 */
export function usePagedQuery<
  TItem,
  TParams extends QueryParams = QueryParams,
>(
  options: UsePagedQueryOptions<TItem, TParams>,
): UseQueryResult<PageResponse<TItem>, ApiError> {
  const { scope, path, page, filters, dateRange, params, itemSchema } =
    options;

  return useQuery<PageResponse<TItem>, ApiError>({
    queryKey: buildQueryKey(scope, {
      page,
      filters,
      range: dateRange,
      params,
    }),
    queryFn: ({ signal }) =>
      fetchPage<TItem>(
        path,
        toQueryParams({
          page,
          filters,
          // Resolved now, so a rolling preset always ends at request time.
          range:
            dateRange === undefined ? undefined : resolveTimeRange(dateRange),
          params,
        }),
        { signal, schema: itemSchema },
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
