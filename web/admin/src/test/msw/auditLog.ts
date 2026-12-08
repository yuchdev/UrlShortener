import { HttpResponse } from 'msw';

import type { AuditLogEntry } from '../../model/auditLog';
import { paginate, parseDeclaredQuery } from './consoleUsers';
import {
  apiErrorResponse,
  mockBackend,
  rejectIfRateLimited,
  rejectUnlessAuthorized,
} from './mockBackend';

/**
 * Mock of `GET /admin/api/v1/audit-log` (-> `audit.list`), reconciled with
 * the real listener (Task 07.0/05; pinned on the binary by
 * `e2e/contract.spec.ts` and `e2e/audit-log.spec.ts`). What it models:
 *
 *  - session check, then the Admin check (`403 not_authorized`,
 *    "permission denied" - `audit.list` requires `manage_users`), then the
 *    per-session read budget (`429 rate_limited` + `Retry-After`);
 *  - the strict parser with exactly these names: `from`, `to`, `user`,
 *    `action`, `result`, `target_type`, `target_id`, `page`, `page_size`,
 *    plus `sort_by` / `sort_direction`, which are known names with no
 *    acceptable value: the order is fixed, so either of them is
 *    `400 invalid_request`. Anything else - `bucket`, `timezone`, a
 *    shared filter - a repeat or an empty segment is `400` as well;
 *  - `from` / `to`: UTC epoch seconds, each optional, `0..4,000,000,000`,
 *    `from <= to`, at most 366 days apart; both ends inclusive;
 *  - the five filters match the whole value exactly (case-sensitive; an
 *    empty value matches only an empty field); a value over 128 UTF-8
 *    bytes or with a control byte is `400 invalid_request`;
 *  - fixed order: newest first; the envelope
 *    `{items,total,page,page_size}`, `page_size` capped at 500;
 *  - an item is `{occurred_at, console_user, transport, action,
 *    target_type?, target_id?, result, request_id?, fields,
 *    source_present}`: epoch-second `occurred_at`, absent optionals
 *    omitted (not `null`), `fields` always an array of argument NAMES,
 *    and no source hash in any form.
 *
 * Not modelled: the `audit.read` row the real route writes (at most one
 * per session and window) for a served or refused read, and the rows the
 * identity routes write for their reads. Rows are served in the order of
 * the data set, which is newest first like the server's.
 */

/**
 * The current time in epoch seconds. Fixtures are dated relative to it, so
 * they fall inside the default "last 24 hours" range of the console.
 */
export function auditNow(): number {
  return Math.floor(Date.now() / 1000);
}

/**
 * Builds one audit row fixture.
 *
 * @param index Position in the data set: the row is `index` minutes
 *   older than {@link auditNow}.
 * @param overrides Fields to replace.
 * @returns A command-origin row (`link.update` by `alice`).
 */
export function makeAuditEntry(
  index: number,
  overrides: Partial<AuditLogEntry> = {},
): AuditLogEntry {
  return {
    occurred_at: auditNow() - index * 60,
    console_user: 'alice',
    transport: 'admin',
    action: 'link.update',
    target_id: `lnk_${String(index).padStart(6, '0')}`,
    result: 'ok',
    fields: ['enabled'],
    source_present: false,
    ...overrides,
  };
}

/** Size of the default data set. */
export const DEFAULT_AUDIT_COUNT = 60;

function defaultEntries(): AuditLogEntry[] {
  return Array.from({ length: DEFAULT_AUDIT_COUNT }, (_, offset) => {
    const index = offset + 1;
    if (index % 10 === 0) {
      // A transport row as the listener writes it: a sign-in with a
      // recorded peer, the `session` target type and no target id.
      return makeAuditEntry(index, {
        action: 'login.success',
        result: 'success',
        target_type: 'session',
        target_id: undefined,
        fields: [],
        source_present: true,
      });
    }
    return makeAuditEntry(index);
  });
}

let entries = defaultEntries();

/** Test-facing controls of the audit-log mock. */
export const mockAuditLog = {
  /** Restores the default data set. */
  reset(): void {
    entries = defaultEntries();
  },
  /** Replaces the data set (any order; the route sorts newest first). */
  seed(next: readonly AuditLogEntry[]): void {
    entries = next.map((entry) => ({ ...entry }));
  },
  /** Adds one row, as an event recorded after the page loaded. */
  append(entry: AuditLogEntry): void {
    entries = [...entries, { ...entry }];
  },
};

/** The parameter names `GET /audit-log` accepts a value for. */
export const AUDIT_DECLARED_PARAMS = [
  'from',
  'to',
  'user',
  'action',
  'result',
  'target_type',
  'target_id',
  'page',
  'page_size',
] as const;

/**
 * Names the route knows but refuses with any value: the order is fixed.
 * (They are not "unknown query parameter"s, which is why the real message
 * differs.)
 */
export const AUDIT_REFUSED_SORT_PARAMS = ['sort_by', 'sort_direction'] as const;

const FILTERS = [
  ['user', 'console_user'],
  ['action', 'action'],
  ['result', 'result'],
  ['target_type', 'target_type'],
  ['target_id', 'target_id'],
] as const;

const MAX_EPOCH = 4_000_000_000;
const MAX_RANGE = 366 * 86_400;

function invalid(message: string): Response {
  return apiErrorResponse(400, 'invalid_request', message);
}

function parseEpoch(raw: string | undefined): number | undefined | null {
  if (raw === undefined) {
    return undefined;
  }
  if (!/^\d{1,10}$/.test(raw) || Number(raw) > MAX_EPOCH) {
    return null;
  }
  return Number(raw);
}

function isMalformed(value: string): boolean {
  if (new TextEncoder().encode(value).length > 128) {
    return true;
  }
  for (let index = 0; index < value.length; index += 1) {
    const code = value.charCodeAt(index);
    if (code < 0x20 || code === 0x7f) {
      return true;
    }
  }
  return false;
}

function seconds(entry: AuditLogEntry): number {
  return typeof entry.occurred_at === 'number'
    ? entry.occurred_at
    : Math.floor(Date.parse(entry.occurred_at) / 1000);
}

/** `GET /audit-log`. */
export function auditLogResponse(request: Request): Response {
  const rejection = rejectUnlessAuthorized(request);
  if (rejection !== null) {
    return rejection;
  }
  if (mockBackend.session?.permissions.includes('console_users:manage') !== true) {
    return apiErrorResponse(403, 'not_authorized', 'permission denied');
  }
  const limited = rejectIfRateLimited();
  if (limited !== null) {
    return limited;
  }
  const query = parseDeclaredQuery(new URL(request.url).search, [
    ...AUDIT_DECLARED_PARAMS,
    ...AUDIT_REFUSED_SORT_PARAMS,
  ]);
  if (query instanceof Response) {
    return query;
  }
  if (query.has('sort_by') !== query.has('sort_direction')) {
    return invalid('sort_by and sort_direction must be supplied together');
  }
  if (query.has('sort_by')) {
    return invalid('invalid sort_by');
  }
  const from = parseEpoch(query.get('from'));
  const to = parseEpoch(query.get('to'));
  if (from === null) {
    return invalid('invalid value for parameter: from');
  }
  if (to === null) {
    return invalid('invalid value for parameter: to');
  }
  if (from !== undefined && to !== undefined) {
    if (from > to) {
      return invalid('from must not be after to');
    }
    if (to - from > MAX_RANGE) {
      return invalid('range exceeds 366 days');
    }
  }
  let rows = entries.filter((entry) => {
    const at = seconds(entry);
    return (from === undefined || at >= from) && (to === undefined || at <= to);
  });
  for (const [param, key] of FILTERS) {
    const wanted = query.get(param);
    if (wanted === undefined) {
      continue;
    }
    if (isMalformed(wanted)) {
      return invalid(`invalid value for parameter: ${param}`);
    }
    rows = rows.filter((entry) => entry[key] === wanted);
  }
  rows = [...rows].sort((left, right) => seconds(right) - seconds(left));
  const page = paginate(query, rows);
  return page instanceof Response ? page : HttpResponse.json(page);
}
