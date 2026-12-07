import type { UiPermission } from './auth';
import type { LinkStatusFilter } from './filters';

/**
 * Export jobs of the admin console (Task 08.0, ADR 0004 §6-§7, rulings
 * D1-D5).
 *
 * An export is a server job: `POST /admin/api/v1/exports/{kind}` answers
 * `202 {id,state}`, and `GET /admin/api/v1/exports/{id}` returns the job
 * record. A finished record carries the **whole file** as a string in
 * `result.data`; there is no download URL and no server file (D1). The
 * console saves that string through a `Blob` (see `saveTextFile`) and
 * never renders it.
 *
 * Everything here is a UI model. The server enforces every rule on its
 * own: who may export what, the caps, and who may read a result.
 */

/** What can be exported; also the last path segment of the `POST` route. */
export const EXPORT_KINDS = ['analytics', 'url-pairs', 'redirect-events'] as const;

/** One of {@link EXPORT_KINDS}. */
export type ExportKind = (typeof EXPORT_KINDS)[number];

/** File formats on the wire (`format`). */
export const EXPORT_FORMATS = ['csv', 'json', 'ndjson'] as const;

/** One of {@link EXPORT_FORMATS}. */
export type ExportFormat = (typeof EXPORT_FORMATS)[number];

/** What the console knows about one export kind. */
export interface ExportKindInfo {
  /** Label of the choice. */
  label: string;
  /** One sentence on what the file holds. */
  description: string;
  /** Path below `/admin/api/v1`. */
  path: string;
  /**
   * The UI permission whose presence offers the kind. A hint: the server
   * refuses `redirect-events` for a read-only session whatever is shown.
   */
  permission: UiPermission;
  /** The formats the command accepts, default first. */
  formats: readonly ExportFormat[];
  /** Whether the command takes the time range (`from` / `to`). */
  ranged: boolean;
  /** Whether the command can be restricted to one link (`slug`). */
  bySlug: boolean;
  /** Stem of the saved file's name. */
  fileStem: string;
  /** What to try when the result is over a cap. */
  narrowHint: string;
}

/**
 * The three exports (`export.analytics`, `link.export`, `export.events`).
 * `redirect-events` is Admin-only: `auth.me` lists `exports:create_raw`
 * for the Admin role alone.
 */
export const EXPORT_KIND_INFO: Readonly<Record<ExportKind, ExportKindInfo>> = {
  analytics: {
    label: 'Analytics (aggregate counts)',
    description:
      'One row per time bucket: redirects, successful, failed and ' +
      'suspicious counts. No visitor data.',
    path: '/exports/analytics',
    permission: 'exports:create_aggregate',
    formats: ['csv', 'json'],
    ranged: true,
    bySlug: true,
    fileStem: 'analytics',
    narrowHint: 'Choose a shorter date range or a larger bucket, or one link.',
  },
  'url-pairs': {
    label: 'URL pairs',
    description:
      'The links themselves: target URL and short code (CSV), or every ' +
      'setting of each link (NDJSON).',
    path: '/exports/url-pairs',
    permission: 'exports:create_aggregate',
    formats: ['csv', 'ndjson'],
    ranged: false,
    bySlug: false,
    fileStem: 'url-pairs',
    narrowHint: 'Narrow the list with a search text, a tag or a campaign.',
  },
  'redirect-events': {
    label: 'Redirect events (raw, masked)',
    description:
      'One row per redirect attempt: event id, time, status, domain, ' +
      'referrer origin and user agent. No IP address and no visitor or ' +
      'fingerprint identifier.',
    path: '/exports/redirect-events',
    permission: 'exports:create_raw',
    formats: ['csv', 'json'],
    ranged: true,
    bySlug: true,
    fileStem: 'redirect-events',
    narrowHint: 'Choose a shorter date range, or export one link.',
  },
};

/** Labels of the formats. */
export const EXPORT_FORMAT_LABELS: Readonly<Record<ExportFormat, string>> = {
  csv: 'CSV',
  json: 'JSON',
  ndjson: 'NDJSON (one link per line)',
};

/**
 * MIME type of each format. Never `text/html`: the file is data, and a
 * browser that opens it must not run it.
 */
export const EXPORT_MIME_TYPES: Readonly<Record<ExportFormat, string>> = {
  csv: 'text/csv',
  json: 'application/json',
  ndjson: 'application/x-ndjson',
};

/** The pinned server limits, for the explanations the console shows. */
export const EXPORT_LIMITS = {
  /** Longest time range, in days. */
  rangeDays: 366,
  /** Most redirect-event rows in one export. */
  eventRows: 50_000,
  /** Most analytics rows (buckets) in one export. */
  analyticsRows: 10_000,
  /** Largest result, in bytes (1 MiB). */
  resultBytes: 1024 * 1024,
  /** How many finished jobs the server remembers. */
  retainedJobs: 256,
} as const;

/** Job states the server reports. */
export const EXPORT_JOB_STATES = [
  'queued',
  'running',
  'succeeded',
  'failed',
  'cancelled',
] as const;

/** One of {@link EXPORT_JOB_STATES}. */
export type ExportJobState = (typeof EXPORT_JOB_STATES)[number];

/** The answer to a `POST /exports/{kind}`: `202 {id,state}`. */
export interface ExportTicket {
  /** Job id, `j-<digits>`. */
  id: string;
  /** State at acceptance (`queued`). */
  state: ExportJobState;
}

/** The result of a finished export. */
export interface ExportResult {
  /** Number of data rows in the file. */
  rows: number;
  /** The whole file. Saved as it is; never rendered. */
  data: string;
}

/** The job record of `GET /exports/{id}`. */
export interface ExportJob {
  /** Job id. */
  id: string;
  /** The command that runs (`export.analytics`, `link.export`, ...). */
  command: string;
  /** Lifecycle state. */
  state: ExportJobState;
  /** Rows written so far; `total` is `0` when it is not known ahead. */
  progress: { done: number; total: number };
  /** Present once the job has succeeded. */
  result?: ExportResult;
  /** Present for a failed or cancelled job; value-free. */
  error?: { code: string; message: string };
}

/** Grammar of a job id, as the route accepts it. */
export const EXPORT_JOB_ID_PATTERN = /^j-\d{1,18}$/;

/**
 * Checks a job id before it is put into a request path.
 *
 * @param value Any text.
 * @returns `true` for `j-<digits>`.
 */
export function isExportJobId(value: string): boolean {
  return EXPORT_JOB_ID_PATTERN.test(value);
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isState(value: unknown): value is ExportJobState {
  return (EXPORT_JOB_STATES as readonly unknown[]).includes(value);
}

function isCount(value: unknown): value is number {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0;
}

/**
 * Structural check of a `202` answer; runs in every build.
 *
 * @param body A parsed response body.
 * @returns `true` for `{id: 'j-<digits>', state}`.
 */
export function isExportTicket(body: unknown): body is ExportTicket {
  return (
    isRecord(body) &&
    typeof body.id === 'string' &&
    isExportJobId(body.id) &&
    isState(body.state)
  );
}

/**
 * Structural check of a job record; runs in every build.
 *
 * A record is refused (`invalid_response`) when it claims success without
 * a string `data` and a row count: the console never saves a partial or
 * malformed result. A failed or cancelled record must carry no result.
 *
 * @param body A parsed response body.
 * @returns `true` when `body` is a usable job record.
 */
export function isExportJob(body: unknown): body is ExportJob {
  if (
    !isRecord(body) ||
    typeof body.id !== 'string' ||
    !isExportJobId(body.id) ||
    typeof body.command !== 'string' ||
    !isState(body.state) ||
    !isRecord(body.progress) ||
    !isCount(body.progress.done) ||
    !isCount(body.progress.total)
  ) {
    return false;
  }
  const { result, error } = body;
  if (body.state === 'succeeded') {
    return (
      isRecord(result) && isCount(result.rows) && typeof result.data === 'string'
    );
  }
  if (result !== undefined) {
    return false;
  }
  if (body.state === 'failed' || body.state === 'cancelled') {
    return (
      isRecord(error) &&
      typeof error.code === 'string' &&
      typeof error.message === 'string'
    );
  }
  return error === undefined;
}

/**
 * Whether a job has stopped changing.
 *
 * @param state A job state.
 * @returns `true` for `succeeded`, `failed` and `cancelled`.
 */
export function isTerminalState(state: ExportJobState): boolean {
  return state === 'succeeded' || state === 'failed' || state === 'cancelled';
}

/** Filters of a URL-pairs export: the ones `link.export` declares. */
export interface ExportLinkFilters {
  /** Lifecycle filter; omitted means active links. */
  status?: LinkStatusFilter;
  /** Search text (slug or target URL). */
  q?: string;
  /** Exact tag. */
  tag?: string;
  /** Exact campaign name. */
  campaign?: string;
}

/** One export request, before it is put on the wire. */
export type ExportRequest =
  | {
      kind: 'analytics';
      format: ExportFormat;
      /** Range start and end (inclusive), UTC epoch seconds. */
      from: number;
      to: number;
      /** Bucket granularity. */
      bucket: 'hour' | 'day' | 'week';
      /** Restricts the export to one link. */
      slug?: string;
    }
  | {
      kind: 'redirect-events';
      format: ExportFormat;
      from: number;
      to: number;
      slug?: string;
    }
  | {
      kind: 'url-pairs';
      format: ExportFormat;
      filters?: ExportLinkFilters;
    };

function dropEmpty(
  members: Record<string, string | number | undefined>,
): Record<string, string | number> {
  return Object.fromEntries(
    Object.entries(members).filter(
      (entry): entry is [string, string | number] =>
        entry[1] !== undefined && entry[1] !== '',
    ),
  );
}

/**
 * Builds the JSON body of an export request from an explicit list of
 * members: the routes refuse any argument the command does not declare,
 * and a `path` member in particular (the admin listener writes no files).
 *
 * @param request The request.
 * @returns The body; absent and empty members are left out.
 * @throws Error when `format` is not one the kind accepts (a programming
 *   error: the form offers only the kind's formats).
 */
export function exportRequestBody(
  request: ExportRequest,
): Record<string, string | number> {
  if (!EXPORT_KIND_INFO[request.kind].formats.includes(request.format)) {
    throw new Error('exportRequestBody: format not offered for this export');
  }
  switch (request.kind) {
    case 'analytics':
      return dropEmpty({
        format: request.format,
        from: request.from,
        to: request.to,
        bucket: request.bucket,
        slug: request.slug,
      });
    case 'redirect-events':
      return dropEmpty({
        format: request.format,
        from: request.from,
        to: request.to,
        slug: request.slug,
      });
    case 'url-pairs':
      return dropEmpty({
        format: request.format,
        status: request.filters?.status,
        q: request.filters?.q,
        tag: request.filters?.tag,
        campaign: request.filters?.campaign,
      });
  }
}

function pad(value: number): string {
  return String(value).padStart(2, '0');
}

/**
 * Name of the saved file. Built from fixed text and the current UTC time
 * only - never from a server string or a filter value - so it cannot
 * carry a path, a control character or a misleading extension.
 *
 * @param kind What was exported.
 * @param format Its format.
 * @param nowMs Current time in epoch milliseconds.
 * @returns E.g. `url-shortener-analytics-20261206-101500Z.csv`.
 */
export function exportFileName(
  kind: ExportKind,
  format: ExportFormat,
  nowMs: number = Date.now(),
): string {
  const now = new Date(nowMs);
  const stamp =
    `${String(now.getUTCFullYear())}${pad(now.getUTCMonth() + 1)}` +
    `${pad(now.getUTCDate())}-${pad(now.getUTCHours())}` +
    `${pad(now.getUTCMinutes())}${pad(now.getUTCSeconds())}Z`;
  return `url-shortener-${EXPORT_KIND_INFO[kind].fileStem}-${stamp}.${format}`;
}

/**
 * Whether a failed job says its result was over a cap (row cap or the
 * 1 MiB size cap). The server then keeps no partial content.
 *
 * @param error The job's `error`.
 * @returns `true` for the over-cap failure.
 */
export function isOverCapFailure(error: {
  code: string;
  message: string;
}): boolean {
  return (
    (error.code === 'invalid_field' || error.code === 'invalid_request') &&
    error.message.startsWith('result too large')
  );
}

/**
 * Delay before the next status request. Starts short, doubles, and stays
 * at five seconds: a finished job is noticed quickly and a long one costs
 * a dozen requests a minute, far below the session's read budget.
 *
 * @param polls Status answers received so far.
 * @returns Milliseconds to wait.
 */
export function exportPollDelayMs(polls: number): number {
  const exponent = Math.min(Math.max(0, Math.floor(polls)), 4);
  return Math.min(EXPORT_POLL_BASE_MS * 2 ** exponent, EXPORT_POLL_MAX_MS);
}

/** First delay between status requests. */
export const EXPORT_POLL_BASE_MS = 400;

/** Longest delay between status requests. */
export const EXPORT_POLL_MAX_MS = 5_000;

/**
 * Status answers after which the console stops asking by itself (about
 * ten minutes); the operator can then check again by hand.
 */
export const EXPORT_MAX_POLLS = 125;

/**
 * Formats a byte count for the "saved" line.
 *
 * @param bytes Size in bytes.
 * @returns E.g. `512 B`, `1.4 KiB`, `1.0 MiB`.
 */
export function formatByteSize(bytes: number): string {
  if (bytes < 1024) {
    return `${String(bytes)} B`;
  }
  if (bytes < 1024 * 1024) {
    return `${(bytes / 1024).toFixed(1)} KiB`;
  }
  return `${(bytes / (1024 * 1024)).toFixed(1)} MiB`;
}
