import {
  keepPreviousData,
  useQuery,
  type UseQueryResult,
} from '@tanstack/react-query';
import { useMemo, useState } from 'react';

import type { ApiError, QueryParams } from '../api/apiClient';
import {
  LINK_ANALYTICS_LIST_SCOPE,
  linkAnalyticsRowSchema,
  linkAnalyticsScope,
  linkEventRowSchema,
  linkVisitorRowSchema,
  rangeKeyParams,
  referrerRowSchema,
} from '../api/linkAnalyticsApi';
import {
  describeApiError,
  fetchPage,
  fetchResource,
  toQueryParams,
  type SchemaLoader,
} from '../api/queryApi';
import { buildQueryKey, type QueryScope } from '../api/queryKeys';
import { useAuth } from '../auth/useAuth';
import { resolveTimeRange, type DateRangeState } from '../model/analytics';
import type { SeriesPoint } from '../model/analyticsOverview';
import type { AdminFilters } from '../model/filters';
import {
  EVENT_PAGINATION,
  isLinkSummary,
  isLinkTimeseries,
  LINK_ANALYTICS_PAGINATION,
  LINK_ANALYTICS_PATH,
  linkAnalyticsPath,
  parseStatusCode,
  REFERRER_PAGINATION,
  toSeriesPoints,
  VISITOR_PAGINATION,
  type AppliedRange,
  type LinkAnalyticsRow,
  type LinkEventRow,
  type LinkSummary,
  type LinkVisitorRow,
  type ReferrerRow,
} from '../model/linkAnalytics';
import type {
  PageExtra,
  PageRequest,
  PageResponse,
} from '../model/pagination';
import type { SearchParamsCodec } from '../model/searchParams';
import { useDateRange } from './useDateRange';
import { useLinkListFilters } from './useLinkListFilters';
import { retryRead } from './usePagedQuery';
import { usePagination } from './usePagination';
import { useSearchParamsState } from './useSearchParamsState';

/** A result together with the range it was requested for. */
export interface Ranged<T> {
  /** The result. */
  body: T;
  /** The `from` / `to` / `bucket` the request carried. */
  range: AppliedRange;
}

/** A read in every state a page renders (the dashboard's pattern). */
export interface KeptResult<T> {
  /**
   * The result to show, if any. It answers the current selection unless
   * `stale` or `updating` is set.
   */
  data: T | undefined;
  /** The latest failure, or `null`. */
  error: ApiError | null;
  /** `data` is an earlier result kept because a retryable request failed. */
  stale: boolean;
  /** `data` is the previous selection's result while the new one loads. */
  updating: boolean;
  /** No result and no failure yet. */
  loading: boolean;
  /** A request is in flight. */
  isFetching: boolean;
  /** Repeats the request. */
  retry: () => void;
}

/**
 * Adds "keep the last good result, labelled" to a query: when a request
 * for a different selection fails in a way a retry can fix (`429`,
 * network, `5xx`), the result that was on screen stays available, flagged
 * `stale`. Mount it under a `key` per link so one link's result is never
 * kept for another.
 *
 * @typeParam T The result type.
 * @param query A React Query result using `keepPreviousData`.
 * @returns The state to render.
 */
export function useKeptResult<T>(
  query: UseQueryResult<T, ApiError>,
): KeptResult<T> {
  const { data: currentData, error, isFetching, isPlaceholderData } = query;
  const [lastData, setLastData] = useState(currentData);
  if (currentData !== undefined && currentData !== lastData) {
    setLastData(currentData);
  }
  const retryable = error !== null && describeApiError(error).retryable;
  const data = currentData ?? (retryable ? lastData : undefined);
  const { refetch } = query;
  return {
    data,
    error,
    stale: error !== null && data !== undefined,
    updating: error === null && isPlaceholderData,
    loading: data === undefined && error === null,
    isFetching,
    retry: () => {
      void refetch();
    },
  };
}

/** `from` / `to` of the selection, resolved at request time. */
function wireRange(dateRange: DateRangeState): AppliedRange {
  const { from, to, bucket } = resolveTimeRange(dateRange);
  return { from, to, bucket };
}

/**
 * The summary of one link for the global time range
 * (`GET /analytics/links/{slug}` with `from`, `to`).
 *
 * @param slug A valid slug.
 * @returns The summary with the range it covers.
 */
export function useLinkSummary(slug: string): KeptResult<Ranged<LinkSummary>> {
  const { dateRange } = useDateRange();
  const { hasPermission } = useAuth();
  return useKeptResult(
    useQuery<Ranged<LinkSummary>, ApiError>({
      queryKey: buildQueryKey(linkAnalyticsScope(slug, 'summary'), {
        params: rangeKeyParams(dateRange),
      }),
      queryFn: async ({ signal }) => {
        const range = wireRange(dateRange);
        const body = await fetchResource<LinkSummary>(
          linkAnalyticsPath(slug),
          { from: range.from, to: range.to },
          { signal, guard: isLinkSummary },
        );
        return { body, range };
      },
      placeholderData: keepPreviousData,
      retry: retryRead,
      enabled: hasPermission('analytics:read'),
    }),
  );
}

/**
 * The redirect time series of one link
 * (`GET .../{slug}/timeseries` with `from`, `to`, `bucket`).
 *
 * @param slug A valid slug.
 * @returns Points (bucket starts in epoch seconds) with their range.
 */
export function useLinkTimeseries(
  slug: string,
): KeptResult<Ranged<SeriesPoint[]>> {
  const { dateRange } = useDateRange();
  const { hasPermission } = useAuth();
  return useKeptResult(
    useQuery<Ranged<SeriesPoint[]>, ApiError>({
      queryKey: buildQueryKey(linkAnalyticsScope(slug, 'timeseries'), {
        range: dateRange,
      }),
      queryFn: async ({ signal }) => {
        const range = wireRange(dateRange);
        const body = await fetchResource(
          linkAnalyticsPath(slug, 'timeseries'),
          { ...range },
          { signal, guard: isLinkTimeseries },
        );
        return { body: toSeriesPoints(body), range };
      },
      placeholderData: keepPreviousData,
      retry: retryRead,
      enabled: hasPermission('analytics:read'),
    }),
  );
}

interface PagedReadOptions<TItem> {
  scope: QueryScope;
  path: string;
  page: PageRequest;
  /** Sent as `from` / `to` when given. */
  dateRange?: DateRangeState;
  filters?: AdminFilters;
  /** Further parameters, sent and keyed as they are. */
  params?: QueryParams;
  schema?: SchemaLoader<TItem>;
  /** Envelope members the route adds beside `items`. */
  extras?: readonly PageExtra[];
  /** `false` holds the request back. Defaults to `true`. */
  enabled?: boolean;
}

/**
 * One page of an analytics list. Unlike `usePagedQuery`, a time range is
 * sent as `from` / `to` only: these routes declare neither `bucket` nor
 * `timezone` and refuse what they do not declare.
 */
function usePagedRead<TItem>(
  options: PagedReadOptions<TItem>,
): UseQueryResult<PageResponse<TItem>, ApiError> {
  const { scope, path, page, dateRange, filters, params, schema, extras } =
    options;
  const { hasPermission } = useAuth();
  return useQuery<PageResponse<TItem>, ApiError>({
    queryKey: buildQueryKey(scope, {
      page,
      filters,
      params: {
        ...params,
        ...(dateRange === undefined ? {} : rangeKeyParams(dateRange)),
      },
    }),
    queryFn: ({ signal }) => {
      const range =
        dateRange === undefined ? undefined : wireRange(dateRange);
      return fetchPage<TItem>(
        path,
        toQueryParams({
          page,
          filters,
          params: {
            ...params,
            ...(range === undefined ? {} : { from: range.from, to: range.to }),
          },
        }),
        { signal, schema, extras },
      );
    },
    placeholderData: keepPreviousData,
    retry: retryRead,
    enabled: hasPermission('analytics:read') && (options.enabled ?? true),
  });
}

const TRACKING_EXTRA = ['tracking'] as const satisfies readonly PageExtra[];
const TRUNCATED_EXTRA = ['truncated'] as const satisfies readonly PageExtra[];

/**
 * The per-link analytics list (`GET /analytics/links`) with URL-backed
 * pagination and the URL-pair filters, for the global time range. The
 * page carries `tracking: {available}` beside its items. The `status`
 * filter follows the same role rule as the URL-pair list
 * (`useLinkListFilters`).
 *
 * @returns Pagination, filters, the `status` values to offer, and the
 *   current page.
 */
export function useLinkAnalyticsList() {
  const { dateRange } = useDateRange();
  const pagination = usePagination(LINK_ANALYTICS_PAGINATION);
  const { filters, statusOptions, ready } = useLinkListFilters();
  const query = usePagedRead<LinkAnalyticsRow>({
    scope: LINK_ANALYTICS_LIST_SCOPE,
    path: LINK_ANALYTICS_PATH,
    page: pagination.pageRequest,
    filters: filters.filters,
    dateRange,
    schema: linkAnalyticsRowSchema,
    extras: TRACKING_EXTRA,
    // Not before the role is known: it decides the `status` filter.
    enabled: ready,
  });
  return { pagination, filters, statusOptions, query };
}

/**
 * Referrers of one link (`GET .../{slug}/referrers`; `from`, `to`, `page`,
 * `page_size`), most frequent first. The page carries `truncated`. URL
 * keys: `ref_page`, `ref_page_size`.
 *
 * @param slug A valid slug.
 * @returns Pagination and the current page.
 */
export function useLinkReferrers(slug: string) {
  const { dateRange } = useDateRange();
  const pagination = usePagination(REFERRER_PAGINATION);
  const query = usePagedRead<ReferrerRow>({
    scope: linkAnalyticsScope(slug, 'referrers'),
    path: linkAnalyticsPath(slug, 'referrers'),
    page: pagination.pageRequest,
    dateRange,
    schema: referrerRowSchema,
    extras: TRUNCATED_EXTRA,
  });
  return { pagination, query };
}

/**
 * Visitors of one link (`GET .../{slug}/visitors`; `page`, `page_size`
 * only: the route takes no time range). The page carries
 * `tracking: {available}`; while that is `false` the list is empty
 * because nothing is collected, not because nobody visited. URL keys:
 * `vis_page`, `vis_page_size`.
 *
 * Admin-only since Task 05.0 (a visitor traversal): the request is held
 * back unless the session carries the admin hint (`console_users:manage`),
 * so a read-only session never sends it. Mount it for admins only.
 *
 * @param slug A valid slug.
 * @returns Pagination and the current page.
 */
export function useLinkVisitors(slug: string) {
  const pagination = usePagination(VISITOR_PAGINATION);
  const { hasPermission } = useAuth();
  const query = usePagedRead<LinkVisitorRow>({
    scope: linkAnalyticsScope(slug, 'visitors'),
    path: linkAnalyticsPath(slug, 'visitors'),
    page: pagination.pageRequest,
    schema: linkVisitorRowSchema,
    extras: TRACKING_EXTRA,
    enabled: hasPermission('console_users:manage'),
  });
  return { pagination, query };
}

/** URL key of the event table's status filter. */
export const EVENT_STATUS_KEY = 'ev_status';

interface EventFilterState {
  status_code?: number;
}

const eventFilterCodec: SearchParamsCodec<EventFilterState> = {
  keys: [EVENT_STATUS_KEY],
  parse: (raw) => {
    const code = parseStatusCode(raw[EVENT_STATUS_KEY]);
    return code === undefined ? {} : { status_code: code };
  },
  serialize: (state) => ({ [EVENT_STATUS_KEY]: state.status_code }),
};

const EVENT_FILTER_OPTIONS = { resetKeys: ['ev_page'] };

/**
 * Recent redirect events of one link (`GET .../{slug}/events`; `from`,
 * `to`, `status_code`, `page`, `page_size`), newest first. URL keys:
 * `ev_page`, `ev_page_size`, `ev_status`.
 *
 * @param slug A valid slug.
 * @returns Pagination, the status filter with its setter, and the page.
 */
export function useLinkEvents(slug: string) {
  const { dateRange } = useDateRange();
  const pagination = usePagination(EVENT_PAGINATION);
  const [filter, setFilter] = useSearchParamsState(
    eventFilterCodec,
    EVENT_FILTER_OPTIONS,
  );
  const statusCode = filter.status_code;
  const params = useMemo<QueryParams>(
    () => (statusCode === undefined ? {} : { status_code: statusCode }),
    [statusCode],
  );
  const query = usePagedRead<LinkEventRow>({
    scope: linkAnalyticsScope(slug, 'events'),
    path: linkAnalyticsPath(slug, 'events'),
    page: pagination.pageRequest,
    dateRange,
    params,
    schema: linkEventRowSchema,
  });
  return {
    pagination,
    statusCode,
    /** Applies (or, with `undefined`, clears) the status filter. */
    setStatusCode: (code: number | undefined) => {
      setFilter(() => (code === undefined ? {} : { status_code: code }), {
        replace: true,
      });
    },
    query,
  };
}
