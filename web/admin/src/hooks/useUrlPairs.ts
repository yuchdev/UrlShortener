import type { SchemaLoader } from '../api/queryApi';
import {
  URL_PAIR_PAGINATION,
  URL_PAIRS_PATH,
  type UrlPair,
} from '../model/urlPairs';
import { useLinkListFilters } from './useLinkListFilters';
import { usePagedQuery } from './usePagedQuery';
import { usePagination } from './usePagination';

// Development/test only: in a release build the loader (and with it the
// schema module) is dropped from the bundle.
const itemSchema: SchemaLoader<UrlPair> | undefined = import.meta.env.DEV
  ? () => import('../api/urlPairSchemas').then((module) => module.urlPairSchema)
  : undefined;

/**
 * The URL-pair list (`GET /admin/api/v1/url-pairs` -> `link.list`) with its
 * URL-backed pagination and filters.
 *
 * @returns `pagination` and `filters` (state plus transitions), the
 *   `status` values to offer the viewer (see `useLinkListFilters`), and
 *   the React Query result of the current page. Read the `query` fields
 *   you render during render, as usual with React Query.
 */
export function useUrlPairs() {
  const pagination = usePagination(URL_PAIR_PAGINATION);
  const { filters, statusOptions, ready } = useLinkListFilters();
  const query = usePagedQuery<UrlPair>({
    scope: ['url-pairs', 'list'],
    path: URL_PAIRS_PATH,
    page: pagination.pageRequest,
    filters: filters.filters,
    itemSchema,
    // Not before the role is known: it decides the `status` filter.
    enabled: ready,
  });
  return { pagination, filters, statusOptions, query };
}
