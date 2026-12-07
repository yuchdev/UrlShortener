import type { ServerTime } from './linkAnalytics';
import type { PaginationConfig } from './pagination';
import type {
  RawSearch,
  SearchParamsCodec,
  SearchPatch,
} from './searchParams';

/**
 * The admin audit log (`audit.list`, ADR 0004 §6/§8 as amended
 * 2026-12-03, and the Task 07.0 backend spec 02).
 *
 * Reconciled with the real listener (Task 07.0/05; pinned by
 * `e2e/contract.spec.ts` and `e2e/audit-log.spec.ts`). What it was seen
 * to record:
 *
 *  - sign-in rows (`login.success`, `login.failure`, `logout`,
 *    `login.throttled`) and transport refusals (`permission_denied` with
 *    result `not_authenticated` / `csrf_failed` /
 *    `unsupported_media_type`): `target_type` `session`, a recorded peer,
 *    no `target_id`, no `request_id`. A refusal of a request that carried
 *    a valid session names that session's user; one without a session
 *    has an **empty** `console_user`;
 *  - command rows (`user.*`, `link.update`, ...): result `ok` or the
 *    command error name (`not_authorized`, `invalid_field`,
 *    `slug_conflict`, `not_found`), `fields` = the supplied argument
 *    names minus the addressing one (`["password","role"]` for
 *    `user.create`), `target_id` = an opaque id on success, no
 *    `target_type`, no peer;
 *  - `audit.read` (`target_type` `audit_log`): at most one per session
 *    and window, for a served or a refused read of this log, with a
 *    recorded peer;
 *  - identity reads (Task 05.0): `visitor.list|get|related`,
 *    `fingerprint.list|get|related`, `ip.list|get|related` with
 *    `target_type` `visitor|fingerprint|ip`, the surrogate id as
 *    `target_id` on the `get` / `related` rows, a `request_id`, a
 *    recorded peer and empty `fields`; result `ok` or `not_authorized`,
 *    at most one row per session, command and window. A `404`, a `400`
 *    and a `429` leave no row;
 *  - `admin.create_first_admin` with transport `cli`.
 *
 * The source of a row is stored server-side as a keyed digest and is
 * never returned: `source_present` is all the console learns.
 *
 * Order: newest first, and strictly so - rows of the same second come in
 * reverse insertion order (the server keeps a sequence number).
 */

/**
 * One audit row as the console receives it (`AuditView`).
 *
 * There is **no source hash**: the server states only whether the row has
 * a recorded network peer (`source_present`). `fields` are the NAMES of
 * the arguments a command was given - never a value. Every string is
 * untrusted: `console_user` of a failed sign-in is whatever the caller
 * typed, and field names are supplied by the caller as well.
 */
export interface AuditLogEntry {
  /** When it happened (UTC epoch seconds, or an RFC 3339 string). */
  occurred_at: ServerTime;
  /**
   * The acting console user - or, for a failed sign-in, the name tried;
   * empty when the writer knew none (a refused anonymous request).
   */
  console_user: string;
  /** Where the event came from, e.g. `admin`. */
  transport: string;
  /** Event or command name, e.g. `login.failure`, `user.disable`. */
  action: string;
  /** Kind of the target (`session`, `audit_log`); absent on command rows. */
  target_type?: string;
  /** Opaque id of the target; absent when there is none. */
  target_id?: string;
  /** Outcome: `success` / `failure`, `ok`, or a refusal name. */
  result: string;
  /** Correlation id; absent unless the writer recorded one. */
  request_id?: string;
  /**
   * Argument names of a command row. The server always sends the array
   * (empty for a transport row); it is optional here for tolerance.
   */
  fields?: string[];
  /** Whether the row has a recorded (hashed, server-side) network peer. */
  source_present: boolean;
}

/** Path of the audit log, below `/admin/api/v1`. */
export const AUDIT_LOG_PATH = '/audit-log';

/**
 * Pagination of the audit log. The order is fixed by the server (newest
 * first): there is no sort field, so `sort_by` / `sort_direction` are
 * never sent.
 */
export const AUDIT_LOG_PAGINATION = {
  sortFields: [],
} as const satisfies PaginationConfig<never>;

/** The exact-match filters of `audit.list`, by wire name. */
export const AUDIT_FILTER_FIELDS = [
  'user',
  'action',
  'result',
  'target_type',
  'target_id',
] as const;

/** Name of an audit filter. */
export type AuditFilterField = (typeof AUDIT_FILTER_FIELDS)[number];

/** The audit filter set; every field is optional. */
export type AuditFilters = Partial<Record<AuditFilterField, string>>;

/** Display names of the audit filters. */
export const AUDIT_FILTER_LABELS: Readonly<Record<AuditFilterField, string>> =
  {
    user: 'Console user',
    action: 'Action',
    result: 'Result',
    target_type: 'Target type',
    target_id: 'Target ID',
  };

/**
 * The byte cap of an audit filter value: the server answers `400
 * invalid_request` to a longer one (and to one holding a control byte).
 * It is also the cap the audit writer applies to every stored field, so
 * no stored value is longer.
 */
export const MAX_AUDIT_FILTER_BYTES = 128;

const UTF8 = new TextEncoder();

function hasControlCharacter(value: string): boolean {
  for (let index = 0; index < value.length; index += 1) {
    const code = value.charCodeAt(index);
    if (code < 0x20 || code === 0x7f) {
      return true;
    }
  }
  return false;
}

/** Outcome of checking the text of one audit filter control. */
export type AuditFilterDraft =
  | {
      /** The text is acceptable. */
      ok: true;
      /** The value to apply; `''` means "no filter". */
      value: string;
    }
  | {
      /** The text cannot become a filter. */
      ok: false;
      /** What is wrong with it, for display next to the control. */
      message: string;
    };

/**
 * Checks the text of an audit filter, the one validation used for what a
 * control may commit and for what a URL may carry. All five filters share
 * one grammar: exact-match text of at most {@link MAX_AUDIT_FILTER_BYTES}
 * UTF-8 bytes without control characters. Surrounding blanks are removed
 * (stored values carry none); nothing else is changed - the match is
 * exact and case-sensitive.
 *
 * @param text Untrusted text.
 * @returns `ok` with the value (`''` for blank text), or not `ok` with a
 *   message.
 */
export function parseAuditFilterDraft(text: string): AuditFilterDraft {
  const trimmed = text.trim();
  if (hasControlCharacter(trimmed)) {
    return {
      ok: false,
      message: 'Remove the control characters (tabs, line breaks).',
    };
  }
  const bytes = UTF8.encode(trimmed).length;
  if (bytes > MAX_AUDIT_FILTER_BYTES) {
    return {
      ok: false,
      message:
        `Too long: ${String(bytes)} bytes, the limit is ` +
        `${String(MAX_AUDIT_FILTER_BYTES)}.`,
    };
  }
  return { ok: true, value: trimmed };
}

/**
 * Validates a filter set, dropping every blank or malformed value.
 *
 * @param input Candidate values, trusted or not.
 * @returns A filter set that is safe to send and to put in a query key:
 *   only the declared names, only acceptable values.
 */
export function normalizeAuditFilters(
  input: Readonly<Record<string, string | undefined>>,
): AuditFilters {
  const filters: AuditFilters = {};
  for (const field of AUDIT_FILTER_FIELDS) {
    const value = input[field];
    if (value === undefined) {
      continue;
    }
    const result = parseAuditFilterDraft(value);
    if (result.ok && result.value !== '') {
      filters[field] = result.value;
    }
  }
  return filters;
}

/**
 * URL codec of the audit filters. URL keys are the wire names; an invalid
 * URL value is dropped, i.e. "no filter".
 */
export const auditFiltersCodec: SearchParamsCodec<AuditFilters> = {
  keys: AUDIT_FILTER_FIELDS,
  parse(raw: RawSearch): AuditFilters {
    return normalizeAuditFilters(raw);
  },
  serialize(state: AuditFilters): SearchPatch {
    return { ...normalizeAuditFilters(state) };
  },
};

/**
 * The actions whose rows were written for a caller that had **not** been
 * authenticated - so `console_user` is whatever that caller supplied, not
 * an identity. `login.failure` is the only one that carries such a name:
 * `login.throttled` and a `permission_denied` without a session are
 * written with an empty `console_user`, and a `permission_denied` that
 * does carry a name was refused on a valid session - that name is the
 * session's verified user.
 */
export const UNAUTHENTICATED_ACTIONS: readonly string[] = ['login.failure'];

/**
 * Tells whether a row comes from an unauthenticated source.
 *
 * @param entry The row.
 * @returns `true` when its `console_user` must not be read as an
 *   authenticated actor.
 */
export function isUnauthenticatedSource(
  entry: Pick<AuditLogEntry, 'action'>,
): boolean {
  return UNAUTHENTICATED_ACTIONS.includes(entry.action);
}

function isOptionalString(value: unknown): boolean {
  return value === undefined || typeof value === 'string';
}

/**
 * Structural check of an audit row.
 *
 * @param body Any parsed JSON value.
 * @returns `true` when the documented keys are present with their types.
 */
export function isAuditLogEntry(body: unknown): body is AuditLogEntry {
  if (typeof body !== 'object' || body === null || Array.isArray(body)) {
    return false;
  }
  const row = body as Record<string, unknown>;
  return (
    (typeof row.occurred_at === 'number' ||
      typeof row.occurred_at === 'string') &&
    typeof row.console_user === 'string' &&
    typeof row.transport === 'string' &&
    typeof row.action === 'string' &&
    typeof row.result === 'string' &&
    typeof row.source_present === 'boolean' &&
    isOptionalString(row.target_type) &&
    isOptionalString(row.target_id) &&
    isOptionalString(row.request_id) &&
    (row.fields === undefined ||
      (Array.isArray(row.fields) &&
        row.fields.every((name) => typeof name === 'string')))
  );
}
