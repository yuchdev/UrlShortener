import {
  AUDIT_LOG_PATH,
  normalizeAuditFilters,
  type AuditFilters,
  type AuditLogEntry,
} from '../model/auditLog';
import type { PageRequest, PageResponse } from '../model/pagination';
import { fetchPage, type SchemaLoader } from './queryApi';
import type { QueryScope } from './queryKeys';

/**
 * The audit log read (`GET /admin/api/v1/audit-log` -> `audit.list`,
 * Admin-only).
 *
 * The route refuses any parameter it does not declare (`400
 * invalid_request`), so the query is built here from an explicit list and
 * nothing is spread into it: `from`, `to` (UTC epoch seconds), `user`,
 * `action`, `result`, `target_type`, `target_id`, `page`, `page_size`.
 * `sort_by` / `sort_direction` are never sent: the route knows the names
 * but refuses any value (`400 invalid_request`; the order is newest
 * first, fixed). Nor are `bucket` / `timezone` (the global time range
 * supplies only its two ends). `from` / `to` are at most 4,000,000,000
 * and at most 366 days apart, which `resolveTimeRange` guarantees.
 */

/** Key scope of every audit-log query. */
export const AUDIT_LOG_SCOPE = ['auditLog'] as const satisfies QueryScope;

/** Development/test only: dropped from a release bundle. */
const entrySchema: SchemaLoader<AuditLogEntry> | undefined = import.meta.env
  .DEV
  ? () =>
      import('./auditLogSchemas').then((module) => module.auditLogEntrySchema)
  : undefined;

/** One audit-log request. */
export interface AuditLogRequest {
  /** Page and page size; a sort, if present, is not sent. */
  page: Pick<PageRequest, 'page' | 'page_size'>;
  /** Range start and end, UTC epoch seconds. */
  range: { from: number; to: number };
  /** Exact-match filters; revalidated before sending. */
  filters: AuditFilters;
}

/**
 * Reads one page of the audit log.
 *
 * @param request Page, time range and filters.
 * @param signal Abort signal.
 * @returns The page, newest first.
 * @throws ApiError `not_authorized` (403: not an Admin session),
 *   `invalid_request` (400), `rate_limited` (429, with
 *   `retryAfterSeconds`), `invalid_response` for a body that is not the
 *   page envelope, plus the common transport failures.
 */
export function fetchAuditLog(
  request: AuditLogRequest,
  signal?: AbortSignal,
): Promise<PageResponse<AuditLogEntry>> {
  const filters = normalizeAuditFilters(request.filters);
  return fetchPage<AuditLogEntry>(
    AUDIT_LOG_PATH,
    {
      from: request.range.from,
      to: request.range.to,
      user: filters.user,
      action: filters.action,
      result: filters.result,
      target_type: filters.target_type,
      target_id: filters.target_id,
      page: request.page.page,
      page_size: request.page.page_size,
    },
    { signal, schema: entrySchema },
  );
}
