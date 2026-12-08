import {
  useMutation,
  useQuery,
  useQueryClient,
  type UseMutationResult,
  type UseQueryResult,
} from '@tanstack/react-query';

import type { ApiError } from '../api/apiClient';
import {
  fetchUrlPair,
  setUrlPairEnabled,
  updateUrlPair,
  urlPairDetailKey,
  URL_PAIRS_SCOPE,
} from '../api/urlPairsApi';
import type { LinkUpdatePatch } from '../model/linkEdit';
import type { UrlPair } from '../model/urlPairs';
import { retryRead } from './usePagedQuery';

/**
 * Reads one URL pair (`GET /admin/api/v1/url-pairs/{slug}`).
 *
 * @param slug The slug.
 * @param enabled `false` holds the request back (e.g. a malformed slug:
 *   nothing is asked of the server).
 * @returns The React Query result, keyed `['url-pairs', 'detail', slug]`.
 */
export function useUrlPair(
  slug: string,
  enabled = true,
): UseQueryResult<UrlPair, ApiError> {
  return useQuery<UrlPair, ApiError>({
    queryKey: urlPairDetailKey(slug),
    queryFn: ({ signal }) => fetchUrlPair(slug, signal),
    retry: retryRead,
    enabled,
  });
}

/** One change to a URL pair. */
export type UrlPairMutation =
  | {
      /** Enable or disable. */
      kind: 'enabled';
      /** The link. */
      slug: string;
      /** The requested state. */
      enabled: boolean;
    }
  | {
      /** Edit of the editable fields. */
      kind: 'update';
      /** The link. */
      slug: string;
      /** Only the changed fields. */
      patch: LinkUpdatePatch;
    };

/**
 * The mutation behind every URL-pair change.
 *
 * Nothing is applied optimistically. The mutation stays pending until the
 * server has confirmed **and** the URL-pair list, the link's detail and its
 * analytics have been refetched, so a control bound to `isPending` is
 * released only when the screen shows the server's state. On failure the
 * cache is untouched: the previous state stays on screen - except for a
 * `409 slug_conflict`, which says the link was deleted elsewhere: the same
 * reads are refetched (before the error is handed to the caller), so the
 * screen shows the link as deleted, without its mutation controls. Never
 * retried automatically.
 *
 * @returns The React Query mutation; `error` is always an `ApiError`.
 */
export function useUrlPairMutation(): UseMutationResult<
  UrlPair | undefined,
  ApiError,
  UrlPairMutation
> {
  const client = useQueryClient();
  const refetchLink = (slug: string) =>
    Promise.all([
      client.invalidateQueries({ queryKey: URL_PAIRS_SCOPE }),
      client.invalidateQueries({ queryKey: ['analytics', 'links'] }),
      client.invalidateQueries({ queryKey: ['analytics', 'link', slug] }),
    ]);
  return useMutation<UrlPair | undefined, ApiError, UrlPairMutation>({
    mutationFn: (change) =>
      change.kind === 'enabled'
        ? setUrlPairEnabled(change.slug, change.enabled)
        : updateUrlPair(change.slug, change.patch),
    onSuccess: async (confirmed, change) => {
      if (confirmed !== undefined) {
        client.setQueryData(urlPairDetailKey(change.slug), confirmed);
      }
      await refetchLink(change.slug);
    },
    onError: async (error, change) => {
      if (error.code === 'slug_conflict') {
        await refetchLink(change.slug);
      }
    },
  });
}
