import { keepPreviousData, useQuery } from '@tanstack/react-query';
import { useCallback, useMemo } from 'react';

import type { ApiError } from '../api/apiClient';
import { AUDIT_LOG_SCOPE, fetchAuditLog } from '../api/auditLogApi';
import { buildQueryKey } from '../api/queryKeys';
import { resolveTimeRange } from '../model/analytics';
import {
  AUDIT_LOG_PAGINATION,
  auditFiltersCodec,
  parseAuditFilterDraft,
  type AuditFilterField,
  type AuditFilters,
  type AuditLogEntry,
} from '../model/auditLog';
import type { PageResponse } from '../model/pagination';
import { useDateRange } from './useDateRange';
import { retryRead } from './usePagedQuery';
import { usePagination } from './usePagination';
import { useSearchParamsState } from './useSearchParamsState';

const RESET_PAGE = { resetKeys: ['page'] } as const;

/** The audit filters of the page plus their transitions. */
export interface AuditFilterControls {
  /** The validated filters, ready for a query key and for the wire. */
  filters: AuditFilters;
  /**
   * Sets or clears one filter and returns the list to its first page.
   * Text the filter model refuses is ignored: the filter keeps its value.
   *
   * @param field The filter.
   * @param text The new value; blank clears it.
   * @param replace `true` for a change made while typing.
   */
  setFilter: (field: AuditFilterField, text: string, replace?: boolean) => void;
  /** Clears every audit filter. */
  clearFilters: () => void;
}

/**
 * The audit log (`GET /admin/api/v1/audit-log` -> `audit.list`) with its
 * URL-backed state: pagination (`page`, `page_size`), the five exact-match
 * filters under their wire names (`user`, `action`, `result`,
 * `target_type`, `target_id`) and the console's global time range, of
 * which only `from` / `to` are sent.
 *
 * The query key is `['auditLog', 'list', {page, range, params}]` with the
 * range **selection** in it; the two timestamps are resolved when the
 * request is issued. The order is the server's (newest first). Nothing
 * polls: the log is read on mount, when its state changes, and on
 * "Refresh". While a changed page or filter loads, the previous rows stay
 * in `data` (`isPlaceholderData`).
 *
 * @returns `pagination`, `filters` and the React Query result.
 */
export function useAuditLog() {
  const pagination = usePagination(AUDIT_LOG_PAGINATION);
  const { dateRange } = useDateRange();
  const [filters, setFilters] = useSearchParamsState(
    auditFiltersCodec,
    RESET_PAGE,
  );
  const { page, page_size: pageSize } = pagination.pageRequest;
  // Exactly what is sent: no sort member can reach the key or the wire.
  const pageRequest = useMemo(
    () => ({ page, page_size: pageSize }),
    [page, pageSize],
  );

  const query = useQuery<PageResponse<AuditLogEntry>, ApiError>({
    queryKey: buildQueryKey([...AUDIT_LOG_SCOPE, 'list'], {
      page: pageRequest,
      range: dateRange,
      params: filters,
    }),
    queryFn: ({ signal }) => {
      // Resolved now, so a rolling preset ends at request time.
      const { from, to } = resolveTimeRange(dateRange);
      return fetchAuditLog(
        { page: pageRequest, range: { from, to }, filters },
        signal,
      );
    },
    placeholderData: keepPreviousData,
    retry: retryRead,
  });

  const setFilter = useCallback<AuditFilterControls['setFilter']>(
    (field, text, replace = false) => {
      const result = parseAuditFilterDraft(text);
      if (!result.ok) {
        return;
      }
      setFilters(
        { [field]: result.value === '' ? undefined : result.value },
        { replace },
      );
    },
    [setFilters],
  );

  const clearFilters = useCallback(() => {
    setFilters(() => ({}));
  }, [setFilters]);

  const controls: AuditFilterControls = { filters, setFilter, clearFilters };
  return { pagination, filters: controls, query };
}
