import { useCallback, useMemo } from 'react';

import {
  createPaginationCodec,
  DEFAULT_SORT_DIRECTION,
  type PageRequest,
  type PaginationConfig,
  type SortDirection,
} from '../model/pagination';
import { useSearchParamsState } from './useSearchParamsState';

/**
 * Pagination state of one list plus its transitions.
 *
 * @typeParam TSort The sort fields the list allows.
 */
export interface PaginationControls<TSort extends string> {
  /** The validated request, ready for a query key and for the wire. */
  pageRequest: PageRequest<TSort>;
  /**
   * Goes to a page (clamped to `1..`).
   *
   * @param page The 1-based page.
   * @param options `{ replace: true }` rewrites the current history entry
   *   instead of pushing one; used when repairing an out-of-range page, so
   *   Back does not return to the page that had to be repaired.
   */
  setPage: (page: number, options?: { replace?: boolean }) => void;
  /** Changes the page size (clamped to `1..500`) and returns to page 1. */
  setPageSize: (pageSize: number) => void;
  /**
   * Sorts by a field and returns to page 1.
   *
   * @param sortBy The field; ignored unless it is in the list's allowlist.
   * @param direction Direction; defaults to the list default.
   */
  setSort: (sortBy: TSort, direction?: SortDirection) => void;
  /**
   * Column-header behaviour: sorting by the current field flips the
   * direction, any other field starts at the list default direction.
   */
  toggleSort: (sortBy: TSort) => void;
  /** Restores the list defaults (clears its URL keys). */
  reset: () => void;
}

/**
 * Pagination and sorting of one list, held in the URL (`page`, `page_size`,
 * `sort_by`, `sort_direction`), built on {@link useSearchParamsState}.
 *
 * Values from the URL are validated and clamped before they are returned:
 * `pageRequest` is always safe to send.
 *
 * @typeParam TSort The sort fields the list allows.
 * @param config The list's settings (sort allowlist, defaults, optional key
 *   prefix). Compared by value, so an inline literal is fine.
 * @returns The current request and its transitions; each transition pushes
 *   one history entry.
 */
export function usePagination<TSort extends string>(
  config: PaginationConfig<TSort>,
): PaginationControls<TSort> {
  // Config is plain JSON: keying the codec on its text keeps the codec
  // stable across renders whatever the identity of `config`.
  const configText = JSON.stringify(config);
  const codec = useMemo(
    () =>
      createPaginationCodec(JSON.parse(configText) as PaginationConfig<TSort>),
    [configText],
  );
  const [pageRequest, setPageRequest] = useSearchParamsState(codec);

  const setPage = useCallback(
    (page: number, options?: { replace?: boolean }) => {
      setPageRequest({ page }, options);
    },
    [setPageRequest],
  );

  const setPageSize = useCallback(
    (pageSize: number) => {
      setPageRequest({ page: 1, page_size: pageSize });
    },
    [setPageRequest],
  );

  const setSort = useCallback(
    (sortBy: TSort, direction?: SortDirection) => {
      setPageRequest({ page: 1, sort_by: sortBy, sort_direction: direction });
    },
    [setPageRequest],
  );

  const toggleSort = useCallback(
    (sortBy: TSort) => {
      setPageRequest((previous) => {
        const fallback =
          (JSON.parse(configText) as PaginationConfig<TSort>)
            .defaultSortDirection ?? DEFAULT_SORT_DIRECTION;
        let direction: SortDirection = fallback;
        if (previous.sort_by === sortBy) {
          direction = previous.sort_direction === 'asc' ? 'desc' : 'asc';
        }
        return {
          ...previous,
          page: 1,
          sort_by: sortBy,
          sort_direction: direction,
        };
      });
    },
    [configText, setPageRequest],
  );

  const reset = useCallback(() => {
    setPageRequest(() => codec.parse({}));
  }, [codec, setPageRequest]);

  return { pageRequest, setPage, setPageSize, setSort, toggleSort, reset };
}
