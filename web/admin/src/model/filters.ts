import {
  parseEnumParam,
  type RawSearch,
  type SearchParamsCodec,
  type SearchPatch,
} from './searchParams';

/**
 * Shared filter vocabulary of the admin API, matching the backend
 * `admin_filter_parser` field for field. Filters travel as flat query
 * parameters under these exact names; an absent filter is simply omitted.
 *
 * There is deliberately no full-IP (`ips:read_full`) and no `bot_status`
 * field (ADR 0004 §5/§11).
 */
export const FILTER_FIELDS = [
  'short_code',
  'target_domain',
  'status',
  'tag',
  'campaign',
  'q',
  'visitor_profile_id',
  'fingerprint_id',
  'ip_id',
  'referrer_domain',
  'risk_level',
] as const;

/** Name of a shared filter. */
export type FilterField = (typeof FILTER_FIELDS)[number];

/** Lifecycle values of the `status` filter (`link.list`). */
export const LINK_STATUS_FILTERS = [
  'all',
  'active',
  'disabled',
  'expired',
  'deleted',
] as const;

/** A `status` filter value. */
export type LinkStatusFilter = (typeof LINK_STATUS_FILTERS)[number];

/** Values of the `risk_level` filter. */
export const RISK_LEVELS = ['low', 'medium', 'high', 'critical'] as const;

/** A risk level. */
export type RiskLevel = (typeof RISK_LEVELS)[number];

/** The shared filter set; every field is optional. */
export interface AdminFilters {
  /** Short code (slug) or a fragment of one. */
  short_code?: string;
  /** Host of the redirect target. */
  target_domain?: string;
  /** Link lifecycle state. */
  status?: LinkStatusFilter;
  /** Exact tag (case-sensitive). */
  tag?: string;
  /** Exact campaign name (case-sensitive). */
  campaign?: string;
  /**
   * Free-text search: on link lists a case-insensitive substring of the
   * short code or the target URL.
   */
  q?: string;
  /** Visitor profile id. */
  visitor_profile_id?: string;
  /** Fingerprint id. */
  fingerprint_id?: string;
  /** IP record id (an opaque id, never an address). */
  ip_id?: string;
  /** Host of the referrer. */
  referrer_domain?: string;
  /** Risk level. */
  risk_level?: RiskLevel;
}

/**
 * Longest free-text filter value (`q`, `tag`, `campaign`). The server
 * counts UTF-8 **bytes** and answers a longer value with `invalid_request`,
 * so the limit is applied to the encoded length here as well.
 */
export const MAX_FILTER_TEXT_LENGTH = 128;

const UTF8 = new TextEncoder();

const CODE_PATTERN = /^[A-Za-z0-9_-]{1,64}$/;

/** Longest hostname the `*_domain` filters accept, in characters. */
export const MAX_DOMAIN_LENGTH = 253;

/** Longest single label (the text between two dots) of a hostname. */
export const MAX_DOMAIN_LABEL_LENGTH = 63;

// One label: letters/digits/hyphens, 1-63 long, no hyphen at either end.
const DOMAIN_LABEL = '[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?';
// The hostname token the server accepts for `target_domain` /
// `referrer_domain` (anything else is `400 invalid_request`): dot-separated
// labels, so no leading/trailing dot and no consecutive dots; at most 253
// characters in total. Matched after lower-casing.
const DOMAIN_PATTERN = new RegExp(
  `^(?=.{1,${String(MAX_DOMAIN_LENGTH)}}$)${DOMAIN_LABEL}(?:\\.${DOMAIN_LABEL})*$`,
);

function hasControlCharacter(value: string): boolean {
  for (let index = 0; index < value.length; index += 1) {
    const code = value.charCodeAt(index);
    if (code < 0x20 || code === 0x7f) {
      return true;
    }
  }
  return false;
}

/** Outcome of checking the text of one filter control. */
export type FilterDraftResult =
  | {
      /** The text is acceptable. */
      ok: true;
      /**
       * The value to apply: trimmed (domains lower-cased), or `''` when the
       * text is blank, which means "no filter".
       */
      value: string;
    }
  | {
      /** The text cannot become a filter. */
      ok: false;
      /** What is wrong with it, for display next to the control. */
      message: string;
    };

function accepted(value: string): FilterDraftResult {
  return { ok: true, value };
}

function refused(message: string): FilterDraftResult {
  return { ok: false, message };
}

function checkText(trimmed: string): FilterDraftResult {
  if (hasControlCharacter(trimmed)) {
    return refused('Remove the control characters (tabs, line breaks).');
  }
  const bytes = UTF8.encode(trimmed).length;
  if (bytes > MAX_FILTER_TEXT_LENGTH) {
    return refused(
      `Too long: ${String(bytes)} bytes, the limit is ` +
        `${String(MAX_FILTER_TEXT_LENGTH)}.`,
    );
  }
  return accepted(trimmed);
}

function checkCode(trimmed: string): FilterDraftResult {
  return CODE_PATTERN.test(trimmed)
    ? accepted(trimmed)
    : refused('Use 1-64 letters, digits, "_" or "-" only.');
}

function checkDomain(trimmed: string): FilterDraftResult {
  const lowered = trimmed.toLowerCase();
  return DOMAIN_PATTERN.test(lowered)
    ? accepted(lowered)
    : refused(
        'Enter a hostname such as example.com: no scheme, port, path, ' +
          'spaces or underscores.',
      );
}

function checkEnum(
  trimmed: string,
  allowed: readonly string[],
): FilterDraftResult {
  const value = parseEnumParam(trimmed, allowed);
  return value === undefined
    ? refused(`Use one of: ${allowed.join(', ')}.`)
    : accepted(value);
}

/**
 * Checks the text of one filter control, the single validation used both
 * for what a control may commit and for what a URL may carry.
 *
 * @param field The filter.
 * @param text Untrusted text, e.g. what the operator has typed so far.
 * @returns `ok` with the cleaned value (`''` for blank text, i.e. "no
 *   filter"), or not `ok` with a message saying what is wrong: a
 *   free-text value (`q`, `tag`, `campaign`) holding a control character
 *   or longer than {@link MAX_FILTER_TEXT_LENGTH} UTF-8 bytes; an id or
 *   short code that is not 1-64 letters, digits, `_` or `-`; a domain that
 *   is not a hostname token (labels of letters, digits and hyphens
 *   separated by single dots, each 1-63 characters with no hyphen at either
 *   end, at most 253 characters in total - no scheme, port, path,
 *   underscore, trailing dot or non-ASCII text, so an IDN host must be
 *   given in punycode); a `status` / `risk_level` outside its vocabulary.
 */
export function parseFilterDraft(
  field: FilterField,
  text: string,
): FilterDraftResult {
  const trimmed = text.trim();
  if (trimmed === '') {
    return accepted('');
  }
  switch (field) {
    case 'status':
      return checkEnum(trimmed, LINK_STATUS_FILTERS);
    case 'risk_level':
      return checkEnum(trimmed, RISK_LEVELS);
    case 'short_code':
    case 'visitor_profile_id':
    case 'fingerprint_id':
    case 'ip_id':
      return checkCode(trimmed);
    case 'target_domain':
    case 'referrer_domain':
      return checkDomain(trimmed);
    case 'tag':
    case 'campaign':
    case 'q':
      return checkText(trimmed);
  }
}

/**
 * Validates one filter value.
 *
 * @param field The filter.
 * @param value Untrusted text.
 * @returns The cleaned value (trimmed; domains lower-cased), or `undefined`
 *   when it is absent, blank or malformed for that field (see
 *   {@link parseFilterDraft} for the rules).
 */
export function normalizeFilterValue(
  field: FilterField,
  value: string | undefined,
): string | undefined {
  if (value === undefined) {
    return undefined;
  }
  const result = parseFilterDraft(field, value);
  return result.ok && result.value !== '' ? result.value : undefined;
}

/**
 * Validates a filter set, dropping every blank or malformed field.
 *
 * @typeParam F The filters a list supports.
 * @param input Candidate values, trusted or not.
 * @param fields The filters to keep; anything else is dropped.
 * @returns A filter set that is safe to send and to put in a query key.
 */
export function normalizeFilters<F extends FilterField>(
  input: Readonly<Partial<Record<FilterField, string | undefined>>>,
  fields: readonly F[],
): Pick<AdminFilters, F> {
  const filters: Partial<Record<FilterField, string>> = {};
  for (const field of fields) {
    const value = normalizeFilterValue(field, input[field]);
    if (value !== undefined) {
      filters[field] = value;
    }
  }
  // Each value was validated against its own field's vocabulary above.
  return filters as Pick<AdminFilters, F>;
}

/**
 * Builds the URL codec of a list's filters. URL keys are the wire names.
 *
 * @typeParam F The filters the list supports.
 * @param fields The filters the list supports (an allowlist).
 * @returns The codec; an invalid URL value is dropped, i.e. "no filter".
 */
export function createFiltersCodec<F extends FilterField>(
  fields: readonly F[],
): SearchParamsCodec<Pick<AdminFilters, F>> {
  return {
    keys: fields,
    parse(raw: RawSearch): Pick<AdminFilters, F> {
      return normalizeFilters(raw, fields);
    },
    serialize(state: Pick<AdminFilters, F>): SearchPatch {
      return { ...normalizeFilters(state, fields) };
    },
  };
}
