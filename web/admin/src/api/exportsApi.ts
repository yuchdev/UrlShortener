import {
  EXPORT_KIND_INFO,
  exportRequestBody,
  isExportJob,
  isExportJobId,
  isExportTicket,
  type ExportJob,
  type ExportRequest,
  type ExportTicket,
} from '../model/exportJob';
import {
  isSystemSettings,
  SETTINGS_PATH,
  type SystemSettings,
} from '../model/settings';
import { ApiError, apiClient } from './apiClient';
import {
  describeApiError,
  fetchResource,
  toApiError,
  type ApiErrorDescription,
  type SchemaLoader,
} from './queryApi';
import { buildQueryKey, type QueryScope } from './queryKeys';

/**
 * Exports and settings of the admin listener (ADR 0004 §7, §9):
 *
 *  - `POST /admin/api/v1/exports/analytics`       -> `export.analytics`;
 *  - `POST /admin/api/v1/exports/url-pairs`       -> `link.export`;
 *  - `POST /admin/api/v1/exports/redirect-events` -> `export.events`
 *    (Admin only: a read-only session is answered `403 not_authorized`);
 *  - `GET  /admin/api/v1/exports/{id}`            -> the job record, with
 *    the whole file in `result.data` once it has succeeded;
 *  - `GET  /admin/api/v1/settings`                -> `system.info`.
 *
 * Each `POST` answers `202 {id,state}`, needs the session and the CSRF
 * token (`apiClient` adds it) and counts against the session's mutation
 * budget (`429 rate_limited`); a full job queue is `503 busy`. There is no
 * download route: the console saves `result.data` itself. A job can be
 * read only by the session that started it, with the permission it
 * needed (`403 not_authorized` otherwise); an id the server does not
 * know - never issued, pushed out by newer jobs, or lost with a restart -
 * is `404 not_found`.
 */

/** Key scope of every export query. Purged on sign-out like all others. */
export const EXPORTS_SCOPE = ['exports'] as const satisfies QueryScope;

/** Key scope of the settings query. */
export const SETTINGS_SCOPE = ['settings'] as const satisfies QueryScope;

// Development/test only: dropped from a release bundle.
const ticketSchema: SchemaLoader<ExportTicket> | undefined = import.meta.env
  .DEV
  ? () =>
      import('./exportSchemas').then((module) => module.exportTicketSchema)
  : undefined;
const jobSchema: SchemaLoader<ExportJob> | undefined = import.meta.env.DEV
  ? () => import('./exportSchemas').then((module) => module.exportJobSchema)
  : undefined;
const settingsSchema: SchemaLoader<SystemSettings> | undefined = import.meta
  .env.DEV
  ? () =>
      import('./exportSchemas').then((module) => module.systemSettingsSchema)
  : undefined;

function invalidResponse(): ApiError {
  return new ApiError(
    0,
    'invalid_response',
    'The server returned an unexpected response',
  );
}

/**
 * Query key of one export job.
 *
 * @param id The job id.
 * @returns `['exports', 'job', id, {}]`.
 */
export function exportJobKey(id: string) {
  return buildQueryKey([...EXPORTS_SCOPE, 'job', id]);
}

/**
 * Starts an export.
 *
 * @param request What to export; the body is built from an explicit list
 *   of members (`exportRequestBody`), never with a `path`.
 * @returns The accepted job's id and state.
 * @throws ApiError `invalid_request` (400: e.g. a range over 366 days),
 *   `not_authorized` (403: raw events as a read-only user),
 *   `rate_limited` (429, with `retryAfterSeconds`), `busy` (503: the job
 *   queue is full), `invalid_response` for an answer that is not
 *   `{id,state}`, plus the common transport failures.
 */
export async function startExport(request: ExportRequest): Promise<ExportTicket> {
  try {
    const body = await apiClient.post<unknown>(
      EXPORT_KIND_INFO[request.kind].path,
      exportRequestBody(request),
    );
    if (!isExportTicket(body)) {
      throw invalidResponse();
    }
    if (ticketSchema !== undefined) {
      if (!(await ticketSchema()).safeParse(body).success) {
        throw invalidResponse();
      }
    }
    return body;
  } catch (error) {
    throw toApiError(error);
  }
}

/**
 * Reads one export job.
 *
 * @param id A job id (`j-<digits>`).
 * @param signal Abort signal.
 * @returns The job record; `result` is present once it has succeeded.
 * @throws ApiError `not_found` (404: the server no longer knows the job),
 *   `not_authorized` (403: another session's job, or the role no longer
 *   permits it), `rate_limited` (429), `invalid_response` for a body that
 *   is not a job record - a "succeeded" one without its data included -
 *   or for a malformed `id` (nothing is requested), plus the common
 *   transport failures.
 */
export function fetchExportJob(
  id: string,
  signal?: AbortSignal,
): Promise<ExportJob> {
  if (!isExportJobId(id)) {
    return Promise.reject(invalidResponse());
  }
  return fetchResource<ExportJob>(
    `/exports/${id}`,
    {},
    { signal, guard: isExportJob, schema: jobSchema },
  );
}

/**
 * Reads the server settings.
 *
 * @param signal Abort signal.
 * @returns The allowlisted settings.
 * @throws ApiError `rate_limited` (429), `invalid_response` for a body
 *   that is not the settings object, plus the common transport failures.
 */
export function fetchSettings(signal?: AbortSignal): Promise<SystemSettings> {
  return fetchResource<SystemSettings>(
    SETTINGS_PATH,
    {},
    { signal, guard: isSystemSettings, schema: settingsSchema },
  );
}

/** The number of jobs the server remembers, for the "lost" explanation. */
const RETAINED_JOBS = 256;

/**
 * Explains a failed export request, where the export routes give a code a
 * meaning of their own; everything else reads as on every other page
 * (`describeApiError`: `429` with its waiting time, `503 busy`, an
 * unreachable server, ...).
 *
 * @param error The failure.
 * @param phase `start` for the `POST`, `status` for a job read.
 * @returns Title, message, whether repeating can help, and the request id.
 */
export function describeExportError(
  error: ApiError,
  phase: 'start' | 'status',
): ApiErrorDescription {
  const base = { requestId: error.requestId };
  if (phase === 'start') {
    if (error.code === 'not_authorized') {
      return {
        ...base,
        title: 'Not allowed',
        message:
          'Your role does not permit this export. Nothing was started.',
        retryable: false,
      };
    }
    if (error.code === 'busy') {
      return {
        ...base,
        title: 'Server busy',
        message:
          'Too many exports are waiting on the server, so this one was ' +
          'not started. Wait for the others to finish, then try again.',
        retryable: true,
      };
    }
    if (error.code === 'invalid_request' || error.code === 'invalid_field') {
      // Value-free by contract: a rule's name, never what was sent.
      return {
        ...base,
        title: 'Export refused',
        message:
          `The server did not accept this export (${error.message}), so ` +
          'nothing was started. A date range may span at most 366 days.',
        retryable: false,
      };
    }
    return describeApiError(error);
  }
  if (error.code === 'not_found') {
    return {
      ...base,
      title: 'Export no longer available',
      message:
        'The server no longer has this export. Results are kept in ' +
        'memory only: they are lost when the server restarts, and only ' +
        `the ${String(RETAINED_JOBS)} most recent jobs are kept. Start ` +
        'the export again.',
      retryable: false,
    };
  }
  if (error.code === 'not_authorized') {
    return {
      ...base,
      title: 'Not allowed',
      message:
        'An export can be read only by the session that started it, with ' +
        'a role that permits it. Start the export again.',
      retryable: false,
    };
  }
  return describeApiError(error);
}
