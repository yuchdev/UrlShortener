import {
  IDENTITY_FILTER_FIELDS,
  IDENTITY_QUERY_SCOPES,
  identityApiPath,
  RELATIONS_BY_KIND,
  type IdentityKind,
  type IdentityListFilters,
  type IdentityRelation,
  type RelatedItemMap,
} from '../model/identity';
import type {
  PageRequest,
  PageResponse,
  PaginationConfig,
} from '../model/pagination';
import type { QueryParams } from './apiClient';
import { fetchPage, fetchResource, type SchemaLoader } from './queryApi';
import type { QueryScope } from './queryKeys';

/**
 * Reads of the identity explorer (Task 05.0; ADR 0004 §6/§7 as amended
 * 2026-12-03), shared by `visitorProfilesApi`, `fingerprintsApi` and
 * `ipsApi`. All `GET`, all Admin-only (`403 not_authorized` otherwise),
 * all counted against the identity rate budget (`429 rate_limited` with
 * `Retry-After`) and audited on the server.
 *
 * | Route | Parameters sent |
 * |---|---|
 * | `/{collection}` | `page`, `page_size`, `sort_by`, `sort_direction`, the list's declared filters |
 * | `/{collection}/{id}` | none |
 * | `/{collection}/{id}/{relation}` | `page`, `page_size` |
 *
 * A route refuses any parameter it does not declare (`400
 * invalid_request`), so each query is built from an explicit list and
 * nothing is spread into it. `{id}` is validated against the surrogate
 * grammar before a path is built (`identityApiPath` throws otherwise) and
 * is the only identifier that ever appears in a URL.
 *
 * Nothing here prefetches: every function is one request, issued because
 * a page or a section the operator opened asked for it.
 */

/**
 * Key scope of an identity query: `[collection, part, ...rest]`, e.g.
 * `['visitorProfiles', 'list']` or `['ips', 'related', id, 'events']`.
 * Holds ids and names only.
 *
 * @param kind The collection.
 * @param rest The kind of read and what it addresses.
 * @returns The scope for `buildQueryKey`.
 */
export function identityScope(
  kind: IdentityKind,
  ...rest: string[]
): QueryScope {
  return [IDENTITY_QUERY_SCOPES[kind], ...rest];
}

/** One identity list request. */
export interface IdentityListRequest {
  /** Page, size and sort (from the list's allowlist). */
  page: PageRequest;
  /** Enumerated filters; only those the list declares are sent. */
  filters: IdentityListFilters;
}

/**
 * The exact query of an identity list request.
 *
 * @param kind The collection.
 * @param request Page and filters.
 * @returns `page`, `page_size`, `sort_by`, `sort_direction` and the
 *   declared filters that are set - nothing else.
 */
export function identityListQuery(
  kind: IdentityKind,
  request: IdentityListRequest,
): QueryParams {
  const declared: readonly (keyof IdentityListFilters)[] =
    IDENTITY_FILTER_FIELDS[kind];
  const query: QueryParams = {
    page: request.page.page,
    page_size: request.page.page_size,
    sort_by: request.page.sort_by,
    sort_direction: request.page.sort_direction,
  };
  if (declared.includes('risk_level')) {
    query.risk_level = request.filters.risk_level;
  }
  if (declared.includes('provider')) {
    query.provider = request.filters.provider;
  }
  return query;
}

/**
 * Reads one page of an identity list.
 *
 * @typeParam TItem The row type.
 * @param kind The collection.
 * @param request Page and filters.
 * @param schema Development/test-only strict row schema.
 * @param signal Abort signal.
 * @returns The page (`{items,total,page,page_size}`).
 * @throws ApiError `not_authorized` (403), `rate_limited` (429, with
 *   `retryAfterSeconds`), `invalid_request` (400), `invalid_response` for
 *   a body that is not the envelope or a row the strict schema refuses,
 *   plus the common transport failures.
 */
export function fetchIdentityList<TItem>(
  kind: IdentityKind,
  request: IdentityListRequest,
  schema: SchemaLoader<TItem> | undefined,
  signal?: AbortSignal,
): Promise<PageResponse<TItem>> {
  return fetchPage<TItem>(
    identityApiPath(kind),
    identityListQuery(kind, request),
    { signal, schema },
  );
}

/** What the explorer needs to know about one identity list. */
export interface IdentityListConfig<TItem, TSort extends string> {
  /** The collection. */
  kind: IdentityKind;
  /** Sort allowlist and defaults. */
  pagination: PaginationConfig<TSort>;
  /** Development/test-only strict row schema. */
  schema: SchemaLoader<TItem> | undefined;
}

/** Checks of a single-record read. */
export interface IdentityRecordChecks<T> {
  /** Structural check, every build. */
  guard: (body: unknown) => body is T;
  /** Development/test-only strict schema. */
  schema: SchemaLoader<T> | undefined;
}

/**
 * Reads one identity record by its surrogate id.
 *
 * @typeParam T The record type.
 * @param kind The collection.
 * @param id A surrogate id; anything else throws before a request exists.
 * @param checks Guard and schema of the body.
 * @param signal Abort signal.
 * @returns The record.
 * @throws ApiError as {@link fetchIdentityList}, plus `not_found` (404).
 */
export function fetchIdentityRecord<T>(
  kind: IdentityKind,
  id: string,
  checks: IdentityRecordChecks<T>,
  signal?: AbortSignal,
): Promise<T> {
  return fetchResource<T>(
    identityApiPath(kind, id),
    {},
    { signal, guard: checks.guard, schema: checks.schema },
  );
}

const schemas = () => import('./identitySchemas');

type RelatedSchemas = {
  [R in IdentityRelation]: SchemaLoader<RelatedItemMap[R]> | undefined;
};

/** Development/test-only row schemas of the related lists. */
const RELATED_SCHEMAS: RelatedSchemas = import.meta.env.DEV
  ? {
      events: () => schemas().then((module) => module.identityEventSchema),
      fingerprints: () =>
        schemas().then((module) => module.relatedFingerprintSchema),
      ips: () => schemas().then((module) => module.relatedIpSchema),
      visitors: () => schemas().then((module) => module.relatedVisitorSchema),
      regenerations: () =>
        schemas().then((module) => module.regenerationSchema),
    }
  : {
      events: undefined,
      fingerprints: undefined,
      ips: undefined,
      visitors: undefined,
      regenerations: undefined,
    };

/**
 * Reads one page of a related list of a record.
 *
 * @typeParam R The relation.
 * @param kind The collection of the record.
 * @param id Its surrogate id.
 * @param relation A relation that kind declares.
 * @param page Page and size; the related routes take no sort.
 * @param signal Abort signal.
 * @returns The page.
 * @throws Error when the kind has no such relation (no such route exists).
 * @throws ApiError as {@link fetchIdentityRecord}.
 */
export function fetchIdentityRelated<R extends IdentityRelation>(
  kind: IdentityKind,
  id: string,
  relation: R,
  page: Pick<PageRequest, 'page' | 'page_size'>,
  signal?: AbortSignal,
): Promise<PageResponse<RelatedItemMap[R]>> {
  const declared: readonly IdentityRelation[] = RELATIONS_BY_KIND[kind];
  if (!declared.includes(relation)) {
    throw new Error('fetchIdentityRelated: relation not declared for kind');
  }
  return fetchPage<RelatedItemMap[R]>(
    identityApiPath(kind, id, relation),
    { page: page.page, page_size: page.page_size },
    { signal, schema: RELATED_SCHEMAS[relation] },
  );
}
