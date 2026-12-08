import {
  parseEnumParam,
  parseIntegerParam,
  type RawSearch,
  type SearchParamsCodec,
  type SearchPatch,
} from './searchParams';

/**
 * Pagination and sorting model of every admin list (plan.md C3).
 *
 * The field names are the wire names of the backend `page_request` /
 * `page_response` primitives: a {@link PageRequest} is sent as query
 * parameters unchanged and a {@link PageResponse} is the JSON body unchanged.
 * Later `*Api.ts` modules import these; they never redefine the shape.
 */

/** Sort directions accepted by `sort_direction`. */
export const SORT_DIRECTIONS = ['asc', 'desc'] as const;

/** A sort direction. */
export type SortDirection = (typeof SORT_DIRECTIONS)[number];

/** First page (pages are 1-based). */
export const DEFAULT_PAGE = 1;
/** Default `page_size` (plan.md C3). */
export const DEFAULT_PAGE_SIZE = 50;
/** Largest `page_size`; the server caps anything above it. */
export const MAX_PAGE_SIZE = 500;
/** Largest page accepted from the URL, whatever the page size. */
export const MAX_PAGE = 1_000_000;
/**
 * Largest row offset `(page - 1) * page_size` the server accepts; a page
 * beyond it is answered with `invalid_request` ("page is out of range"),
 * as captured from the real listener.
 */
export const MAX_OFFSET = 1_000_000;
/** Default sort direction. */
export const DEFAULT_SORT_DIRECTION: SortDirection = 'desc';
/** Page sizes a table offers. */
export const PAGE_SIZE_OPTIONS = [25, 50, 100, 250, 500] as const;

/**
 * Sort fields of registry-backed link lists (`link.list`, plan.md C3). Any
 * other `sort_by` is answered with `invalid_request`.
 */
export const LINK_SORT_FIELDS = ['created_at', 'slug', 'updated_at'] as const;

/** A sort field of a link list. */
export type LinkSortField = (typeof LINK_SORT_FIELDS)[number];

/**
 * Query parameters of a list request.
 *
 * @typeParam TSort The sort fields the list allows.
 */
export interface PageRequest<TSort extends string = string> {
  /** 1-based page number. */
  page: number;
  /** Items per page, `1..500`. */
  page_size: number;
  /** Sort field; omitted to use the server default. */
  sort_by?: TSort;
  /** Sort direction; meaningful only together with `sort_by`. */
  sort_direction?: SortDirection;
}

/**
 * The single response envelope of every admin list.
 *
 * @typeParam T The item type.
 */
export interface PageResponse<T> {
  /** Items of the requested page. */
  items: T[];
  /** Number of items across all pages. */
  total: number;
  /** 1-based page number that was served. */
  page: number;
  /** Page size that was applied (after the server cap). */
  page_size: number;
  /**
   * Whether tracking-fed values of this list are measurements. Sent only
   * by the routes that declare it (`ReadOptions.extras`): the link
   * analytics list and a link's visitor list.
   */
  tracking?: { available: boolean };
  /**
   * `true` when the list was computed from a capped sample. Sent only by
   * a link's referrer list (most recent 50,000 events / 1,000 distinct
   * referrers).
   */
  truncated?: boolean;
}

/** Envelope members a list route may add beside `items`. */
export type PageExtra = 'tracking' | 'truncated';

/**
 * Per-list pagination settings. Plain JSON, so it can be declared once at
 * module scope next to the list's API module.
 *
 * @typeParam TSort The sort fields the list allows.
 */
export interface PaginationConfig<TSort extends string = string> {
  /** Allowlist for `sort_by`; a URL value outside it is ignored. */
  sortFields: readonly TSort[];
  /** Sort field used when the URL names none. */
  defaultSortBy?: TSort;
  /** Direction used when the URL names none. Defaults to `desc`. */
  defaultSortDirection?: SortDirection;
  /** Page size used when the URL names none. Defaults to `50`. */
  defaultPageSize?: number;
  /**
   * Prefix of the URL keys (`<prefix>page`, ...), for a page that hosts more
   * than one table. Defaults to none.
   */
  prefix?: string;
}

/**
 * Forces a page number into `1..MAX_PAGE`.
 *
 * @param page Any number.
 * @returns The clamped integer page; `1` for a non-finite value.
 */
export function clampPage(page: number): number {
  if (!Number.isFinite(page)) {
    return DEFAULT_PAGE;
  }
  return Math.min(MAX_PAGE, Math.max(DEFAULT_PAGE, Math.trunc(page)));
}

/**
 * Last page the server accepts for a page size: the one whose offset
 * `(page - 1) * page_size` is still within {@link MAX_OFFSET}.
 *
 * @param pageSize Page size, already clamped to `1..500`.
 * @returns The largest sendable page, at most {@link MAX_PAGE}.
 */
export function maxPageFor(pageSize: number): number {
  if (!(pageSize > 0)) {
    return DEFAULT_PAGE;
  }
  return Math.min(MAX_PAGE, Math.floor(MAX_OFFSET / pageSize) + 1);
}

/**
 * Forces a page size into `1..500`.
 *
 * @param pageSize Any number.
 * @param fallback Value used for a non-finite input.
 * @returns The clamped integer page size.
 */
export function clampPageSize(
  pageSize: number,
  fallback: number = DEFAULT_PAGE_SIZE,
): number {
  if (!Number.isFinite(pageSize)) {
    return fallback;
  }
  return Math.min(MAX_PAGE_SIZE, Math.max(1, Math.trunc(pageSize)));
}

/**
 * Number of pages needed for `total` items.
 *
 * @param total Item count from a {@link PageResponse}.
 * @param pageSize Page size from the same response.
 * @returns At least `1`, so an empty list still has a first page.
 */
export function pageCount(total: number, pageSize: number): number {
  if (!(total > 0) || !(pageSize > 0)) {
    return 1;
  }
  return Math.ceil(total / pageSize);
}

/**
 * Applies defaults and limits to a possibly partial or out-of-range request.
 *
 * @typeParam TSort The sort fields the list allows.
 * @param input Candidate values (e.g. the current state merged with a patch).
 * @param config The list's settings.
 * @returns A request that is safe to send: page and size clamped (the page
 *   also to the server's offset cap, see {@link maxPageFor}), `sort_by`
 *   inside the allowlist (else the default), a direction present exactly
 *   when a sort field is.
 */
export function normalizePageRequest<TSort extends string>(
  input: Partial<PageRequest<string>>,
  config: PaginationConfig<TSort>,
): PageRequest<TSort> {
  const defaultSize = clampPageSize(
    config.defaultPageSize ?? DEFAULT_PAGE_SIZE,
  );
  const pageSize = clampPageSize(input.page_size ?? defaultSize, defaultSize);
  const request: PageRequest<TSort> = {
    // Also bounded by the server's offset cap, so a hand-edited page can
    // never produce a request the server refuses.
    page: Math.min(clampPage(input.page ?? DEFAULT_PAGE), maxPageFor(pageSize)),
    page_size: pageSize,
  };
  const requested = config.sortFields.find(
    (field) => field === input.sort_by,
  );
  const sortBy = requested ?? config.defaultSortBy;
  if (sortBy !== undefined) {
    request.sort_by = sortBy;
    request.sort_direction =
      // A direction given together with a refused field is dropped with it;
      // one given alone applies to the default field.
      (requested !== undefined || input.sort_by === undefined
        ? input.sort_direction
        : undefined) ??
      config.defaultSortDirection ??
      DEFAULT_SORT_DIRECTION;
  }
  return request;
}

/**
 * Builds the URL codec of one list's pagination state.
 *
 * URL keys: `page`, `page_size`, `sort_by`, `sort_direction` (each behind
 * `config.prefix`). Untrusted input is repaired, never rejected: a
 * non-numeric page or size falls back to the default, `page_size` above 500
 * is capped, `0` is raised to `1`, an unknown `sort_by` or direction falls
 * back to the list default.
 *
 * @typeParam TSort The sort fields the list allows.
 * @param config The list's settings.
 * @returns The codec.
 */
export function createPaginationCodec<TSort extends string>(
  config: PaginationConfig<TSort>,
): SearchParamsCodec<PageRequest<TSort>> {
  const prefix = config.prefix ?? '';
  const pageKey = `${prefix}page`;
  const sizeKey = `${prefix}page_size`;
  const sortKey = `${prefix}sort_by`;
  const directionKey = `${prefix}sort_direction`;
  const defaults = normalizePageRequest({}, config);

  return {
    keys: [pageKey, sizeKey, sortKey, directionKey],
    parse(raw: RawSearch): PageRequest<TSort> {
      return normalizePageRequest(
        {
          page: parseIntegerParam(raw[pageKey]),
          page_size: parseIntegerParam(raw[sizeKey]),
          sort_by: raw[sortKey],
          sort_direction: parseEnumParam(raw[directionKey], SORT_DIRECTIONS),
        },
        config,
      );
    },
    serialize(state: PageRequest<TSort>): SearchPatch {
      const value = normalizePageRequest(state, config);
      const patch: SearchPatch = {};
      if (value.page !== defaults.page) {
        patch[pageKey] = value.page;
      }
      if (value.page_size !== defaults.page_size) {
        patch[sizeKey] = value.page_size;
      }
      if (value.sort_by !== defaults.sort_by) {
        patch[sortKey] = value.sort_by;
      }
      if (
        value.sort_direction !== defaults.sort_direction ||
        // Keep the pair together so a shared link is self-describing.
        value.sort_by !== defaults.sort_by
      ) {
        patch[directionKey] = value.sort_direction;
      }
      return patch;
    },
  };
}
