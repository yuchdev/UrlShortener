/**
 * URL search-param plumbing shared by every query-state model.
 *
 * Query state that must survive a reload or be shareable lives in the URL
 * (never in web storage). Everything read from the URL is **untrusted**: a
 * codec turns raw strings into a valid, defaulted state and never throws.
 */

/** Raw, untrusted search values of the keys a codec owns. */
export type RawSearch = Readonly<Record<string, string | undefined>>;

/** A value a codec may write into the URL. */
export type SearchValue = string | number;

/** Keys to write; `undefined` removes the key from the URL. */
export type SearchPatch = Record<string, SearchValue | undefined>;

/**
 * Two-way mapping between a typed state and URL search params.
 *
 * @typeParam T The typed state.
 */
export interface SearchParamsCodec<T> {
  /** Every search key this codec reads or writes. */
  readonly keys: readonly string[];
  /**
   * Builds a valid state from untrusted input.
   *
   * @param raw Raw values of {@link keys} (absent keys are `undefined`).
   * @returns A valid state; invalid or missing input yields defaults. Never
   *   throws.
   */
  parse(raw: RawSearch): T;
  /**
   * Serialises a state.
   *
   * @param state The state to write.
   * @returns Only the keys whose value differs from the default; omitted
   *   keys are removed from the URL, keeping default views param-free.
   */
  serialize(state: T): SearchPatch;
}

/** Longer search values are ignored outright (treated as absent). */
export const MAX_SEARCH_VALUE_LENGTH = 512;

/**
 * Parses a search string into flat string values, with no type guessing:
 * `?q=1e5&page=2` is `{ q: '1e5', page: '2' }`. Typing and validation are
 * the codecs' job. Installed as the router's `parseSearch`.
 *
 * @param search Search string, with or without the leading `?`.
 * @returns One string per key; the first value wins when a key repeats.
 */
export function parseSearchString(search: string): Record<string, string> {
  const result: Record<string, string> = {};
  for (const [key, value] of new URLSearchParams(search)) {
    if (!Object.hasOwn(result, key)) {
      result[key] = value;
    }
  }
  return result;
}

/**
 * Writes flat search values as a plain query string (the inverse of
 * {@link parseSearchString}). Installed as the router's `stringifySearch`.
 *
 * @param search Values to write. Strings, numbers and booleans are written
 *   as text; `undefined`, `null`, empty strings and non-scalar values are
 *   omitted.
 * @returns The search string with its leading `?`, or `''` when empty.
 */
export function stringifySearchRecord(search: Record<string, unknown>): string {
  const params = new URLSearchParams();
  for (const [key, value] of Object.entries(search)) {
    if (
      (typeof value === 'string' && value !== '') ||
      typeof value === 'number' ||
      typeof value === 'boolean'
    ) {
      params.append(key, String(value));
    }
  }
  const text = params.toString();
  return text === '' ? '' : `?${text}`;
}

/**
 * Router options that keep search params flat strings. Every router of the
 * console (the application's and the tests') spreads these in, so a
 * hand-typed `?q=007` is never reinterpreted as a number.
 */
export const SEARCH_SERIALIZATION = {
  parseSearch: parseSearchString,
  stringifySearch: stringifySearchRecord,
} as const;

/**
 * Extracts the raw string values of `keys` from a search string.
 *
 * @param search Search string, with or without the leading `?`.
 * @param keys Keys to extract.
 * @returns The present, non-oversized values; the first one wins when a key
 *   repeats.
 */
export function readRawSearch(
  search: string,
  keys: readonly string[],
): Record<string, string> {
  const all = parseSearchString(search);
  const raw: Record<string, string> = {};
  for (const key of keys) {
    const value = all[key];
    if (value !== undefined && value.length <= MAX_SEARCH_VALUE_LENGTH) {
      raw[key] = value;
    }
  }
  return raw;
}

/**
 * Parses a plain non-negative decimal integer.
 *
 * @param value Untrusted text.
 * @returns The integer, or `undefined` for anything else (signs, fractions,
 *   exponents, blanks, more than 15 digits).
 */
export function parseIntegerParam(value: string | undefined): number | undefined {
  if (value === undefined || !/^\d{1,15}$/.test(value)) {
    return undefined;
  }
  return Number(value);
}

/**
 * Narrows untrusted text to a member of a fixed vocabulary.
 *
 * @typeParam T The vocabulary member type.
 * @param value Untrusted text.
 * @param allowed The vocabulary.
 * @returns The member, or `undefined` when `value` is not one.
 */
export function parseEnumParam<T extends string>(
  value: string | undefined,
  allowed: readonly T[],
): T | undefined {
  return allowed.find((candidate) => candidate === value);
}
