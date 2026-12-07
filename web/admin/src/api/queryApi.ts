import type { ZodType } from 'zod';

import type { TimeRange } from '../model/analytics';
import type { AdminFilters } from '../model/filters';
import type {
  PageExtra,
  PageRequest,
  PageResponse,
} from '../model/pagination';
import {
  ApiError,
  apiClient,
  isApiError,
  isKnownApiErrorCode,
  type QueryParams,
} from './apiClient';

/**
 * Shared read helpers every feature `*Api.ts` builds on: wire encoding of
 * pagination / filters / time range, response checking, and one error
 * surface ({@link ApiError}) for everything a read can fail with.
 */

/**
 * Lazily supplies a Zod schema. It is only ever called in development and
 * test builds; declare it so the schema module is not bundled otherwise:
 *
 * ```ts
 * const itemSchema = import.meta.env.DEV
 *   ? () => import('./urlPairSchemas').then((m) => m.urlPairSchema)
 *   : undefined;
 * ```
 *
 * @typeParam T The validated type.
 */
export type SchemaLoader<T> = () => Promise<ZodType<T>>;

/** Parts of a read request, each already validated by its model. */
export interface ReadQueryParts {
  /** Pagination and sorting. */
  page?: PageRequest;
  /** Shared filters. */
  filters?: AdminFilters;
  /** Resolved wire time range. */
  range?: TimeRange;
  /** Endpoint-specific parameters. */
  params?: QueryParams;
}

/**
 * Encodes a read request as flat query parameters, exactly as the backend
 * primitives parse them: `page`, `page_size`, `sort_by`, `sort_direction`;
 * one parameter per filter under its own name; `from` / `to` (UTC epoch
 * seconds), `bucket`, `timezone`.
 *
 * @param parts The request parts.
 * @returns The query parameters. Shared names win over a clashing
 *   endpoint-specific parameter; absent values are omitted.
 */
export function toQueryParams(parts: ReadQueryParts): QueryParams {
  return {
    ...parts.params,
    ...parts.filters,
    ...parts.range,
    ...parts.page,
  };
}

function isAbortError(error: unknown): boolean {
  return (
    typeof error === 'object' &&
    error !== null &&
    'name' in error &&
    error.name === 'AbortError'
  );
}

/**
 * Converts anything thrown by a read into an {@link ApiError}.
 *
 * @param error Any caught value.
 * @returns The same `ApiError`, or a `client_error` (status `0`) wrapping an
 *   unexpected failure. The original message is not copied.
 */
export function toApiError(error: unknown): ApiError {
  if (isApiError(error)) {
    return error;
  }
  return new ApiError(0, 'client_error', 'The request could not be completed');
}

/**
 * Tells whether repeating a failed read unchanged can succeed.
 *
 * @param error The failure.
 * @returns `true` for a transport failure or a `5xx`; `false` for every
 *   `4xx` (`invalid_request`, `not_found`, `rate_limited`, ...) and for a
 *   response the client could not understand.
 */
export function isRetryableApiError(error: ApiError): boolean {
  return error.code === 'network_error' || error.status >= 500;
}

/** What a page shows for a failed read. */
export interface ApiErrorDescription {
  /** Short heading. */
  title: string;
  /** Explanation; the server message where it is meant for the operator. */
  message: string;
  /** Whether to offer "Try again". */
  retryable: boolean;
  /** Correlation id to quote in a report, when the server sent one. */
  requestId: string | undefined;
}

/**
 * Shown when a change is refused because the link was soft-deleted in the
 * meantime (`409 slug_conflict` from `PATCH /url-pairs/{slug}`).
 */
export const LINK_DELETED_MESSAGE =
  'This link was deleted; it cannot be edited here.';

/**
 * Shown when the server could not read or write its store (`500
 * repository`; `storage_failure` in the command layer).
 */
export const STORAGE_FAILURE_MESSAGE =
  'The server could not reach its storage, so the request was not ' +
  'completed and nothing was changed. Try again in a moment.';

/** Longest unknown code quoted in a message; the rest is cut. */
const MAX_QUOTED_CODE_LENGTH = 64;

/**
 * The description of a failure the console has no specific text for: a
 * code a newer server added, or a known one that no console request can
 * produce. It names the code and the request id, so a report can quote
 * them wherever the message is shown; the server's own message is not
 * repeated.
 */
function describeUnexplained(error: ApiError): ApiErrorDescription {
  const retryable = isRetryableApiError(error);
  const code =
    error.code.length > MAX_QUOTED_CODE_LENGTH
      ? `${error.code.slice(0, MAX_QUOTED_CODE_LENGTH)}…`
      : error.code;
  const reference =
    error.requestId === undefined
      ? `code: ${code}`
      : `code: ${code}, request ID: ${error.requestId}`;
  return {
    requestId: error.requestId,
    title: 'Something went wrong',
    message:
      `The request failed with an error this console cannot explain (${reference}).` +
      (retryable ? ' Try again.' : ''),
    retryable,
  };
}

/**
 * Maps a failure to display text, the same way on every page - for a
 * failed read and for a refused mutation alike.
 *
 * The mapping is exhaustive over `KnownApiErrorCode`: every known
 * code has a `case`, and the `never` check at the end makes adding a code
 * to `KNOWN_API_ERROR_CODES` a compile error until it is given one. A code
 * outside the vocabulary (a newer server) gets the generic description
 * with the code and the request id in its message.
 *
 * @param error The failure.
 * @returns Title, message, whether a retry makes sense, and the request id.
 */
export function describeApiError(error: ApiError): ApiErrorDescription {
  const { code } = error;
  if (!isKnownApiErrorCode(code)) {
    return describeUnexplained(error);
  }
  const base = { requestId: error.requestId };
  switch (code) {
    case 'invalid_request':
      return {
        ...base,
        title: 'Invalid request',
        message: error.message,
        retryable: false,
      };
    case 'invalid_field':
      // The command layer's name of a refused argument. Its message is
      // value-free by contract: the argument's name and, at most, the rule
      // it broke (`role: not_in_enum`) - never what was sent.
      return {
        ...base,
        title: 'Invalid field',
        message:
          'The server did not accept a field of this request, so nothing ' +
          `was changed (${error.message}).`,
        retryable: false,
      };
    case 'not_found':
      return {
        ...base,
        title: 'Not found',
        message: 'The requested item does not exist.',
        retryable: false,
      };
    case 'not_authenticated':
      return {
        ...base,
        title: 'Signed out',
        message: 'Your session has ended. Sign in again.',
        retryable: false,
      };
    case 'not_authorized':
      return {
        ...base,
        title: 'Not allowed',
        message: 'Your role does not permit this.',
        retryable: false,
      };
    case 'csrf_failed':
      // Not a matter of role: the request lacked the session's CSRF token
      // (or carried a stale one). Nothing was changed on the server.
      return {
        ...base,
        title: 'Request not accepted',
        message:
          'The server did not accept the security token of this session, ' +
          'so nothing was changed. Reload the page and try again.',
        retryable: false,
      };
    case 'unsupported_media_type':
      // `415`: a mutating request that was not sent as JSON. The console
      // always sends JSON, so this is a stale or broken page.
      return {
        ...base,
        title: 'Request not accepted',
        message:
          'The server did not accept the format of this request, so ' +
          'nothing was changed. Reload the page and try again.',
        retryable: false,
      };
    case 'slug_conflict':
      // The only mutation of the console is the PATCH of an existing link,
      // and the server answers it `409 slug_conflict` for one reason: the
      // link was soft-deleted (elsewhere, after this page loaded it).
      return {
        ...base,
        title: 'Link deleted',
        message: LINK_DELETED_MESSAGE,
        retryable: false,
      };
    case 'rate_limited':
      return {
        ...base,
        title: 'Too many requests',
        message:
          error.retryAfterSeconds !== undefined && error.retryAfterSeconds > 0
            ? 'This session sent too many requests. Try again in ' +
              `${String(error.retryAfterSeconds)} s.`
            : 'This session sent too many requests. Wait a moment, then try again.',
        retryable: true,
      };
    case 'repository':
    case 'storage_failure':
      // The server could not read or write its store (`storage_failure`
      // in the command layer, `repository` on the wire). Its message may
      // name hosts or files: it is for the server's log, not shown here.
      return {
        ...base,
        title: 'Storage unavailable',
        message: STORAGE_FAILURE_MESSAGE,
        retryable: isRetryableApiError(error),
      };
    case 'internal_error':
      // The server's own fault: its message is for its log, not for the
      // operator.
      return {
        ...base,
        title: 'Something went wrong',
        message: 'The server failed to complete the request. Try again.',
        retryable: isRetryableApiError(error),
      };
    case 'network_error':
      return {
        ...base,
        title: 'Server unreachable',
        message: 'The server could not be reached.',
        retryable: true,
      };
    case 'invalid_response':
      return {
        ...base,
        title: 'Unexpected response',
        message: 'The server sent a response this console cannot read.',
        retryable: false,
      };
    case 'busy':
      // `503`: the server's job queue is full (an export was asked for
      // while others wait), or a store was locked. Nothing was started.
      return {
        ...base,
        title: 'Server busy',
        message:
          'The server is busy with other work, so nothing was started. ' +
          'Wait a moment, then try again.',
        retryable: true,
      };
    case 'reserved_slug':
    case 'invalid_url':
    case 'invalid_slug':
    case 'unsupported':
    case 'http_error':
      // Known to the vocabulary, but nothing the console sends can be
      // answered with them (it creates no link);
      // `http_error` is the client's name for an error without a code.
      return describeUnexplained(error);
    default: {
      // Exhaustiveness: a code added to `KNOWN_API_ERROR_CODES` without a
      // `case` above does not compile.
      const unhandled: never = code;
      void unhandled;
      return describeUnexplained(error);
    }
  }
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isCount(value: unknown): value is number {
  return typeof value === 'number' && Number.isInteger(value) && value >= 0;
}

function invalidResponse(detail?: string): ApiError {
  return new ApiError(
    200,
    'invalid_response',
    detail === undefined
      ? 'The server returned an unexpected response'
      : `The server returned an unexpected response (${detail})`,
  );
}

/** Per-read options. */
export interface ReadOptions<T> {
  /** Abort signal; React Query supplies one to every query function. */
  signal?: AbortSignal;
  /** Development/test-only schema of the validated part of the body. */
  schema?: SchemaLoader<T>;
  /**
   * Structural check of the body that runs in **every** build ({@link
   * fetchResource} only). Keep it cheap and dependency-free; a body it
   * refuses becomes `invalid_response`.
   */
  guard?: (body: unknown) => body is T;
  /**
   * Envelope members the route sends beside `items` ({@link fetchPage}
   * only): `tracking` (`{available: boolean}`) and / or `truncated`
   * (boolean). A declared member is required in every build - a page
   * without it is `invalid_response`, never a guess - and an undeclared
   * one is refused by the strict development schema.
   */
  extras?: readonly PageExtra[];
}

function hasExtra(body: Record<string, unknown>, extra: PageExtra): boolean {
  if (extra === 'truncated') {
    return typeof body.truncated === 'boolean';
  }
  const { tracking } = body;
  return isRecord(tracking) && typeof tracking.available === 'boolean';
}

/**
 * `GET`s one page of a list.
 *
 * In every build the envelope is checked structurally (`items` array,
 * integer `total` / `page` / `page_size`, and every member declared in
 * `options.extras`). In development and test builds it is additionally
 * validated against the strict Zod envelope and, when `options.schema` is
 * given, every item against that schema.
 *
 * @typeParam TItem The item type.
 * @param path Path below `/admin/api/v1`, starting with `/`.
 * @param query Query parameters, from {@link toQueryParams}.
 * @param options Signal and the optional item schema.
 * @returns The page.
 * @throws ApiError for every failure: the server's code on a non-2xx
 *   answer, `network_error` (status `0`), `invalid_response` for a body
 *   that is not a page envelope, `client_error` for anything unexpected.
 *   An aborted request rethrows its `AbortError` untouched.
 */
export async function fetchPage<TItem>(
  path: string,
  query: QueryParams,
  options: ReadOptions<TItem> = {},
): Promise<PageResponse<TItem>> {
  try {
    const body = await apiClient.get<unknown>(path, {
      query,
      signal: options.signal,
    });
    if (
      !isRecord(body) ||
      !Array.isArray(body.items) ||
      !isCount(body.total) ||
      !isCount(body.page) ||
      !isCount(body.page_size) ||
      !(options.extras ?? []).every((extra) => hasExtra(body, extra))
    ) {
      throw invalidResponse();
    }
    if (import.meta.env.DEV) {
      const schemas = await import('./schemas');
      const item =
        options.schema === undefined
          ? schemas.z.unknown()
          : await options.schema();
      const result = schemas
        .pageResponseSchema(item, options.extras)
        .safeParse(body);
      if (!result.success) {
        throw invalidResponse(schemas.describeSchemaError(result.error));
      }
    }
    // Checked above: structurally always, per item in development/test.
    return body as unknown as PageResponse<TItem>;
  } catch (error) {
    if (isAbortError(error)) {
      throw error;
    }
    throw toApiError(error);
  }
}

/**
 * `GET`s a non-list resource (a detail object, an analytics aggregate).
 *
 * @typeParam T The body type; checked with `options.guard` in every build
 *   and validated against `options.schema` in development and test builds
 *   only.
 * @param path Path below `/admin/api/v1`, starting with `/`.
 * @param query Query parameters, from {@link toQueryParams}.
 * @param options Signal and the optional body schema.
 * @returns The parsed body.
 * @throws ApiError as {@link fetchPage}; an empty body, or one
 *   `options.guard` refuses, is `invalid_response`. An aborted request
 *   rethrows its `AbortError`.
 */
export async function fetchResource<T>(
  path: string,
  query: QueryParams = {},
  options: ReadOptions<T> = {},
): Promise<T> {
  try {
    const body = await apiClient.get<unknown>(path, {
      query,
      signal: options.signal,
    });
    if (body === undefined || body === null) {
      throw invalidResponse();
    }
    if (options.guard !== undefined && !options.guard(body)) {
      throw invalidResponse();
    }
    if (import.meta.env.DEV && options.schema !== undefined) {
      const schemas = await import('./schemas');
      const result = (await options.schema()).safeParse(body);
      if (!result.success) {
        throw invalidResponse(schemas.describeSchemaError(result.error));
      }
    }
    return body as T;
  } catch (error) {
    if (isAbortError(error)) {
      throw error;
    }
    throw toApiError(error);
  }
}
