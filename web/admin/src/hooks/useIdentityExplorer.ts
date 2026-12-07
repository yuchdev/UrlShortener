import {
  keepPreviousData,
  useQuery,
  type UseQueryResult,
} from '@tanstack/react-query';
import { useCallback, useMemo } from 'react';

import type { ApiError, QueryParams } from '../api/apiClient';
import {
  fetchIdentityList,
  fetchIdentityRecord,
  fetchIdentityRelated,
  identityScope,
  type IdentityListConfig,
  type IdentityRecordChecks,
} from '../api/identityApi';
import { buildQueryKey } from '../api/queryKeys';
import {
  createIdentityFiltersCodec,
  createOpenSectionsCodec,
  IDENTITY_FILTER_FIELDS,
  relatedPagination,
  relatedSearchKeys,
  type IdentityFilterField,
  type IdentityKind,
  type IdentityListFilters,
  type IdentityRelation,
  type RelatedItemMap,
} from '../model/identity';
import type { PageResponse } from '../model/pagination';
import { retryRead } from './usePagedQuery';
import { usePagination, type PaginationControls } from './usePagination';
import { useSearchParamsState } from './useSearchParamsState';

/**
 * State and reads of the identity explorer.
 *
 * Every hook here is mounted only inside `AdminOnlyPage`, so none of them
 * runs for a session without the admin hint. None prefetches: a list is
 * read when its page is open, a record when its page is open, and a
 * related list only while its section is open. Nothing is kept anywhere
 * but the in-memory query cache, which logout, a `401` and a `403` on an
 * admin-only page all empty. Query keys hold the collection, the surrogate
 * id, the relation and the declared parameters - nothing else.
 */

const RESET_PAGE = { resetKeys: ['page'] } as const;

/** The filters of an identity list plus their transitions. */
export interface IdentityFilterControls {
  /** The filters the list declares. */
  fields: readonly IdentityFilterField[];
  /** The validated filters, ready for a query key and for the wire. */
  filters: IdentityListFilters;
  /**
   * Sets or clears one filter and returns the list to its first page.
   *
   * @param field The filter.
   * @param value A value of its enumeration; anything else clears it.
   */
  setFilter: (field: IdentityFilterField, value: string) => void;
  /** Clears every filter. */
  clearFilters: () => void;
}

/**
 * An identity list with its URL-backed state: `page`, `page_size`,
 * `sort_by`, `sort_direction` and the list's enumerated filters under
 * their wire names. The query key is `[collection, 'list', {page,
 * params}]`.
 *
 * @typeParam TItem The row type.
 * @typeParam TSort The list's sort fields.
 * @param config The list (`VISITOR_PROFILE_LIST`, ...).
 * @returns Pagination, filter controls and the React Query result.
 */
export function useIdentityList<TItem, TSort extends string>(
  config: IdentityListConfig<TItem, TSort>,
): {
  pagination: PaginationControls<TSort>;
  filters: IdentityFilterControls;
  query: UseQueryResult<PageResponse<TItem>, ApiError>;
} {
  const { kind, schema } = config;
  const fields: readonly IdentityFilterField[] = IDENTITY_FILTER_FIELDS[kind];
  const codec = useMemo(() => createIdentityFiltersCodec(fields), [fields]);
  const pagination = usePagination(config.pagination);
  const [filters, setFilters] = useSearchParamsState(codec, RESET_PAGE);
  const { pageRequest } = pagination;

  const query = useQuery<PageResponse<TItem>, ApiError>({
    queryKey: buildQueryKey(identityScope(kind, 'list'), {
      page: pageRequest,
      params: { ...filters } satisfies QueryParams,
    }),
    queryFn: ({ signal }) =>
      fetchIdentityList<TItem>(
        kind,
        { page: pageRequest, filters },
        schema,
        signal,
      ),
    placeholderData: keepPreviousData,
    retry: retryRead,
  });

  const setFilter = useCallback<IdentityFilterControls['setFilter']>(
    (field, value) => {
      // The codec drops anything outside the enumeration.
      setFilters((previous) =>
        codec.parse({
          risk_level: previous.risk_level,
          provider: previous.provider,
          [field]: value === '' ? undefined : value,
        }),
      );
    },
    [codec, setFilters],
  );
  const clearFilters = useCallback(() => {
    setFilters(() => ({}));
  }, [setFilters]);

  return {
    pagination,
    filters: { fields, filters, setFilter, clearFilters },
    query,
  };
}

/**
 * One identity record by its surrogate id. The key is
 * `[collection, 'detail', id, {}]`.
 *
 * @typeParam T The record type.
 * @param kind The collection.
 * @param id A surrogate id, already validated by the page.
 * @param checks Guard and schema (`VISITOR_PROFILE_RECORD`, ...).
 * @returns The React Query result.
 */
export function useIdentityRecord<T>(
  kind: IdentityKind,
  id: string,
  checks: IdentityRecordChecks<T>,
): UseQueryResult<T, ApiError> {
  return useQuery<T, ApiError>({
    queryKey: buildQueryKey(identityScope(kind, 'detail', id)),
    queryFn: ({ signal }) => fetchIdentityRecord<T>(kind, id, checks, signal),
    retry: retryRead,
  });
}

/** A related list of a record: pagination and the page, when open. */
export interface IdentityRelatedResult<R extends IdentityRelation> {
  /** The relation. */
  relation: R;
  /** Whether the section is open (the list is requested only then). */
  open: boolean;
  /** Pagination under the relation's URL prefix. */
  pagination: PaginationControls<never>;
  /** The React Query result; idle while the section is closed. */
  query: UseQueryResult<PageResponse<RelatedItemMap[R]>, ApiError>;
}

/**
 * A related list of a record (`/{collection}/{id}/{relation}`), requested
 * only while `open` is true. The key is `[collection, 'related', id,
 * relation, {page}]`; its URL keys carry the relation's prefix
 * (`ev_page`, `fp_page_size`, ...).
 *
 * @typeParam R The relation.
 * @param kind The collection of the record.
 * @param id Its surrogate id, already validated.
 * @param relation A relation the kind declares.
 * @param open Whether the section is open.
 * @returns See {@link IdentityRelatedResult}.
 */
export function useIdentityRelated<R extends IdentityRelation>(
  kind: IdentityKind,
  id: string,
  relation: R,
  open: boolean,
): IdentityRelatedResult<R> {
  const pagination = usePagination(relatedPagination(relation));
  const { page, page_size: pageSize } = pagination.pageRequest;
  // Exactly what is sent: no sort member can reach the key or the wire.
  const pageRequest = useMemo(
    () => ({ page, page_size: pageSize }),
    [page, pageSize],
  );
  const query = useQuery<PageResponse<RelatedItemMap[R]>, ApiError>({
    queryKey: buildQueryKey(identityScope(kind, 'related', id, relation), {
      page: pageRequest,
    }),
    queryFn: ({ signal }) =>
      fetchIdentityRelated(kind, id, relation, pageRequest, signal),
    placeholderData: keepPreviousData,
    retry: retryRead,
    enabled: open,
  });
  return { relation, open, pagination, query };
}

/** Which related sections of a detail page are open. */
export interface OpenSections {
  /** Tells whether a section is open. */
  isOpen: (relation: IdentityRelation) => boolean;
  /**
   * Opens or closes a section (one history entry). Closing also drops the
   * section's paging keys from the URL.
   */
  toggle: (relation: IdentityRelation) => void;
}

/**
 * The open related sections of a detail page, kept in the URL
 * (`?open=events,ips`): opening one is the explicit step that requests its
 * list, and a reload or a shared link reproduces exactly those requests.
 *
 * @param kind The kind of record the page shows.
 * @returns See {@link OpenSections}.
 */
export function useOpenSections(kind: IdentityKind): OpenSections {
  const codec = useMemo(() => createOpenSectionsCodec(kind), [kind]);
  const [state, setState] = useSearchParamsState(codec);
  const { open } = state;
  const isOpen = useCallback(
    (relation: IdentityRelation) => open.includes(relation),
    [open],
  );
  const toggle = useCallback(
    (relation: IdentityRelation) => {
      setState(
        (previous) => ({
          open: previous.open.includes(relation)
            ? previous.open.filter((name) => name !== relation)
            : [...previous.open, relation],
        }),
        { resetKeys: relatedSearchKeys(relation) },
      );
    },
    [setState],
  );
  return { isOpen, toggle };
}
