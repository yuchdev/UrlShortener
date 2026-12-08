import { useState } from 'react';

import {
  ANALYTICS_OVERVIEW_PATH,
  ANALYTICS_OVERVIEW_SCOPE,
  ANALYTICS_OVERVIEW_STALE_MS,
  analyticsOverviewSchema,
} from '../api/analyticsApi';
import type { ApiError } from '../api/apiClient';
import { describeApiError } from '../api/queryApi';
import { useAuth } from '../auth/useAuth';
import type { DateRangeState } from '../model/analytics';
import {
  isAnalyticsOverview,
  type AnalyticsOverview,
} from '../model/analyticsOverview';
import { useDateRange } from './useDateRange';
import { useTimeRangeQuery } from './useTimeRangeQuery';

/** What a page needs to render the overview in every state. */
export interface AnalyticsOverviewState {
  /** The selected time range (URL state). */
  dateRange: DateRangeState;
  /**
   * The result to show, if any. It answers the current selection unless
   * `stale` or `updating` is set; its own `range` always says what it covers.
   */
  data: AnalyticsOverview | undefined;
  /** The latest failure, or `null`. */
  error: ApiError | null;
  /**
   * `data` is an earlier result kept on screen because the latest request
   * failed in a way a retry can fix (`rate_limited`, network, `5xx`).
   */
  stale: boolean;
  /** `data` is the previous selection's result while the new one loads. */
  updating: boolean;
  /** No result and no failure yet: show the skeleton. */
  loading: boolean;
  /** A request is in flight. */
  isFetching: boolean;
  /** Repeats the request for the current selection. */
  retry: () => void;
}

/**
 * The analytics overview for the global time range.
 *
 * One query, keyed `['analytics', 'overview', { range }]` with a 30 s stale
 * time; changing the range, bucket or timezone mode issues exactly one new
 * request. Nothing is requested for a user without `analytics:read`. A
 * failure is never retried automatically for a `4xx` (including `429`);
 * when it is one a retry can fix, the last good result stays available,
 * flagged `stale`. The body is checked structurally in every build
 * (`isAnalyticsOverview`); a malformed one is an `invalid_response` error,
 * never rendered.
 *
 * @returns The state to render.
 */
export function useAnalyticsOverview(): AnalyticsOverviewState {
  const { dateRange } = useDateRange();
  const { hasPermission } = useAuth();
  const query = useTimeRangeQuery<AnalyticsOverview>({
    scope: ANALYTICS_OVERVIEW_SCOPE,
    path: ANALYTICS_OVERVIEW_PATH,
    dateRange,
    schema: analyticsOverviewSchema,
    guard: isAnalyticsOverview,
    staleTime: ANALYTICS_OVERVIEW_STALE_MS,
    enabled: hasPermission('analytics:read'),
  });
  const { data: currentData, error, isFetching, isPlaceholderData } = query;

  // The last result that was on screen, recorded during render (React's
  // "derive state from props" pattern): when a request for a *different*
  // selection fails, the query holds no data of its own.
  const [lastData, setLastData] = useState(currentData);
  if (currentData !== undefined && currentData !== lastData) {
    setLastData(currentData);
  }

  const retryable = error !== null && describeApiError(error).retryable;
  const data = currentData ?? (retryable ? lastData : undefined);
  const { refetch } = query;

  return {
    dateRange,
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
