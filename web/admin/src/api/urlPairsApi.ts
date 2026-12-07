import type { LinkUpdatePatch } from '../model/linkEdit';
import { isUrlPair, urlPairPath, type UrlPair } from '../model/urlPairs';
import { apiClient } from './apiClient';
import { fetchResource, toApiError, type SchemaLoader } from './queryApi';
import { buildQueryKey, type QueryScope } from './queryKeys';

/**
 * URL-pair detail and mutations (ADR 0004 §7):
 *
 *  - `GET   /admin/api/v1/url-pairs/{slug}` -> `link.get`, a `LinkView`;
 *  - `PATCH /admin/api/v1/url-pairs/{slug}` -> `link.update`, with a JSON
 *    object holding only `enabled`, `expires_at`, `tags`, `metadata`,
 *    `campaign`. `url`, `slug` and `redirect_type` are immutable and never
 *    sent. `apiClient` adds the JSON content type and the CSRF header. A
 *    soft-deleted link is still read by `GET`, but every `PATCH` of it is
 *    `409 slug_conflict`.
 *
 * A mutation resolves only once the server has answered: nothing here
 * predicts the outcome.
 */

/** Key scope of everything about URL pairs (list, detail). */
export const URL_PAIRS_SCOPE = ['url-pairs'] as const satisfies QueryScope;

// Development/test only: dropped from a release bundle.
const urlPairSchema: SchemaLoader<UrlPair> | undefined = import.meta.env.DEV
  ? () => import('./urlPairSchemas').then((module) => module.urlPairSchema)
  : undefined;

/**
 * Query key of one link's detail.
 *
 * @param slug The slug.
 * @returns `['url-pairs', 'detail', slug, {}]`.
 */
export function urlPairDetailKey(slug: string) {
  return buildQueryKey(['url-pairs', 'detail', slug]);
}

/**
 * Reads one link.
 *
 * @param slug A valid slug (check it with `isValidSlug` first).
 * @param signal Abort signal.
 * @returns The link.
 * @throws ApiError `not_found` (404) for an unknown slug, `invalid_request`
 *   (400) for a malformed one, `invalid_response` for a body that is not a
 *   `LinkView`, plus the common transport failures.
 */
export function fetchUrlPair(
  slug: string,
  signal?: AbortSignal,
): Promise<UrlPair> {
  return fetchResource<UrlPair>(
    urlPairPath(slug),
    {},
    { signal, guard: isUrlPair, schema: urlPairSchema },
  );
}

/**
 * Sends one PATCH and returns the confirmed link when the answer is one.
 *
 * @param slug The slug.
 * @param body The fields to change.
 * @returns The `LinkView` the server answered with, or `undefined` when
 *   the body is something else (callers refetch either way).
 * @throws ApiError `invalid_request` (400), `not_authorized` (403),
 *   `not_found` (404), `slug_conflict` (409: the link is soft-deleted and
 *   takes no change), `rate_limited` (429, with `retryAfterSeconds`),
 *   `network_error`, ...
 */
async function patchUrlPair(
  slug: string,
  body: LinkUpdatePatch,
): Promise<UrlPair | undefined> {
  try {
    const answer = await apiClient.patch<unknown>(urlPairPath(slug), body);
    return isUrlPair(answer) ? answer : undefined;
  } catch (error) {
    throw toApiError(error);
  }
}

/**
 * Enables or disables a link. **The one place** that knows how "set
 * enabled" is spelled on the wire: `PATCH {slug}` with `{"enabled": bool}`.
 * Should the backend expose `POST {slug}/enable|disable` instead, only the
 * body of this function changes.
 *
 * @param slug The slug.
 * @param enabled `false` to disable, `true` to enable.
 * @returns The confirmed link, when the server returned one.
 * @throws ApiError as {@link updateUrlPair}.
 */
export function setUrlPairEnabled(
  slug: string,
  enabled: boolean,
): Promise<UrlPair | undefined> {
  return patchUrlPair(slug, { enabled });
}

/**
 * Updates the editable fields of a link.
 *
 * @param slug The slug.
 * @param patch Only the fields that changed (`buildLinkPatch`).
 * @returns The confirmed link, when the server returned one.
 * @throws ApiError `invalid_request` (400) for a refused field,
 *   `not_authorized` (403), `not_found` (404), `slug_conflict` (409, a
 *   deleted link), `rate_limited` (429), `network_error`, ...
 */
export function updateUrlPair(
  slug: string,
  patch: LinkUpdatePatch,
): Promise<UrlPair | undefined> {
  return patchUrlPair(slug, patch);
}
