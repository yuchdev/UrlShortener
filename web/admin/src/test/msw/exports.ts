import { HttpResponse } from 'msw';

import type { ExportKind } from '../../model/exportJob';
import type { SystemSettings } from '../../model/settings';
import {
  apiErrorResponse,
  mockBackend,
  rejectIfMutationRateLimited,
  rejectIfRateLimited,
  rejectUnlessAuthorized,
} from './mockBackend';

/**
 * Mock of the export and settings routes, shaped after the real listener
 * (captured from the binary; pinned on it by `e2e/exports.spec.ts`):
 *
 *  - `POST /exports/analytics|url-pairs|redirect-events`: session, JSON
 *    content type and CSRF first, then the session's **mutation** budget
 *    (`429 rate_limited` + `Retry-After`). The body must be a JSON object
 *    of the command's declared arguments: `path` is refused ("path
 *    argument is not supported"), an undeclared member is `<name>:
 *    unknown`, a `format` outside the command's list is `format:
 *    not_in_enum` (`link.export` takes `csv|ndjson`, the other two
 *    `csv|json`), `from` / `to` must come together and span at most 366
 *    days ("range exceeds 366 days") - all `400 invalid_request`.
 *    `redirect-events` needs the Admin role: `403 not_authorized`
 *    ("permission denied"). A full queue is `503 busy`. Otherwise
 *    `202 {id: "j-<n>", state: "queued"}`.
 *  - `GET /exports/{id}`: session, then the read budget. An id that is
 *    not `j-<digits>` is the listener's unknown route (`404`, "Route not
 *    found"); an id the server does not hold is `404 not_found` ("export
 *    job not found"); a job of another session, or one whose permission
 *    the reader's role lacks, is `403 not_authorized` ("not authorized").
 *    Otherwise the job record `{id, command, state, progress{done,total},
 *    result?{rows,data}, error?{code,message}, created_at, started_at?,
 *    finished_at?}`. `link.export` results also carry `path: null`. A
 *    failed job has an `error` with the command layer's code (the
 *    over-cap failure is `invalid_field`, "result too large; narrow the
 *    range/filter") and **no** `result`.
 *  - `GET /settings`: session, then the read budget; the `system.info`
 *    object with `read_only` reflecting the caller's role.
 *
 * Not modelled: the audit rows the routes write, and real job timing - a
 * mock job advances by one step per status read (see
 * {@link mockExports.configure}).
 */

/** How the next jobs end. */
export type MockExportOutcome =
  | 'succeeded'
  /** `failed` with the over-cap error. */
  | 'too_large'
  /** `failed` with `internal`. */
  | 'failed'
  | 'cancelled';

interface MockJob {
  id: string;
  kind: ExportKind;
  format: string;
  /** The session that started it (the mock's session marker). */
  owner: string;
  /** Status reads answered so far. */
  reads: number;
  outcome: MockExportOutcome;
  readsBeforeDone: number;
  data: string;
  rows: number;
}

/** One accepted or refused export request, as the mock saw it. */
export interface MockSubmission {
  /** The export type of the route. */
  kind: ExportKind;
  /** The parsed JSON body. */
  body: unknown;
  /** The HTTP status it was answered with. */
  status: number;
}

const COMMANDS: Readonly<Record<ExportKind, string>> = {
  analytics: 'export.analytics',
  'url-pairs': 'link.export',
  'redirect-events': 'export.events',
};

const DECLARED: Readonly<Record<ExportKind, readonly string[]>> = {
  analytics: ['format', 'from', 'to', 'bucket', 'slug', 'link_id'],
  'url-pairs': ['format', 'status', 'q', 'tag', 'campaign'],
  'redirect-events': ['format', 'slug', 'from', 'to', 'status_code'],
};

const FORMATS: Readonly<Record<ExportKind, readonly string[]>> = {
  analytics: ['csv', 'json'],
  'url-pairs': ['csv', 'ndjson'],
  'redirect-events': ['csv', 'json'],
};

/** Sample file contents, as the real commands produce them. */
export const MOCK_EXPORT_DATA: Readonly<
  Record<ExportKind, Readonly<Record<string, { rows: number; data: string }>>>
> = {
  analytics: {
    csv: {
      rows: 2,
      data:
        'bucket_start,redirects,successful_redirects,failed_redirects,suspicious\n' +
        '1796486400,5,4,1,0\n1796490000,2,2,0,0\n',
    },
    json: {
      rows: 1,
      data: '[{"bucket_start":1796428800,"redirects":7,"successful_redirects":6,"failed_redirects":1,"suspicious":0}]',
    },
  },
  'url-pairs': {
    csv: {
      rows: 2,
      data:
        'full_url,slug\nhttps://alpha.example.com/a,e2e-01\n' +
        '"https://beta.example.com/b?x=1,2",e2e-02\n',
    },
    ndjson: {
      rows: 1,
      data: '{"target_url":"https://alpha.example.com/a","slug":"e2e-01","redirect_type":"temporary","enabled":true,"tags":[],"metadata":{}}\n',
    },
  },
  'redirect-events': {
    csv: {
      rows: 2,
      data:
        'event_id,occurred_at,status_code,domain,referrer,user_agent\n' +
        'qZOJ4bXnIvARoixZnz14,1796493570,302,127.0.0.1,https://news.example,plain agent\n' +
        "v6OitenPh3VuSZW3bG2J,1796493571,404,127.0.0.1,,\"'=HYPERLINK(\"\"http://x\"\",\"\"y\"\")\"\n",
    },
    json: {
      rows: 1,
      data: '[{"event_id":"qZOJ4bXnIvARoixZnz14","occurred_at":1796493570,"status_code":302,"domain":"127.0.0.1","referrer":"https://news.example","user_agent":"plain agent","slug":"e2e-01"}]',
    },
  },
};

const MAX_EPOCH = 4_000_000_000;
const MAX_RANGE = 366 * 86_400;
const STAMP = '2026-12-05T18:00:12Z';

interface ExportsState {
  jobs: Map<string, MockJob>;
  nextId: number;
  outcome: MockExportOutcome;
  readsBeforeDone: number;
  override: { rows: number; data: string } | null;
  busy: number;
  submissions: MockSubmission[];
}

function initialExports(): ExportsState {
  return {
    jobs: new Map(),
    nextId: 1,
    outcome: 'succeeded',
    readsBeforeDone: 0,
    override: null,
    busy: 0,
    submissions: [],
  };
}

let state = initialExports();

/** Test-facing controls of the export mock. */
export const mockExports = {
  /** Restores the default behaviour and forgets every job. */
  reset(): void {
    state = initialExports();
  },
  /**
   * Sets how jobs accepted from now on behave.
   *
   * @param options `outcome`: how they end (default `succeeded`);
   *   `readsBeforeDone`: status reads answered `queued` (the first) or
   *   `running` before the terminal state (default `0`: the first read is
   *   terminal, as on an idle real server); `result`: the file to return
   *   instead of the sample of {@link MOCK_EXPORT_DATA}.
   */
  configure(options: {
    outcome?: MockExportOutcome;
    readsBeforeDone?: number;
    result?: { rows: number; data: string };
  }): void {
    state.outcome = options.outcome ?? state.outcome;
    state.readsBeforeDone = options.readsBeforeDone ?? state.readsBeforeDone;
    state.override = options.result ?? state.override;
  },
  /**
   * Makes the job queue look full: the next `count` export requests (all
   * by default) answer `503 busy`.
   *
   * @param count How many requests to refuse.
   */
  setBusy(count = Number.POSITIVE_INFINITY): void {
    state.busy = count;
  },
  /** Forgets every job, as a server restart does. */
  restart(): void {
    state.jobs.clear();
  },
  /** Every export request seen, oldest first. */
  get submissions(): readonly MockSubmission[] {
    return state.submissions;
  },
  /** Ids of the jobs the mock holds, oldest first. */
  get jobIds(): string[] {
    return [...state.jobs.keys()];
  },
};

function invalid(message: string): Response {
  return apiErrorResponse(400, 'invalid_request', message);
}

/** The mock's stand-in for a session id: the session's CSRF value. */
function sessionMarker(): string {
  return mockBackend.csrf;
}

function isAdmin(): boolean {
  return mockBackend.session?.role === 'admin';
}

function isEpoch(value: unknown): value is number {
  return (
    typeof value === 'number' &&
    Number.isSafeInteger(value) &&
    value >= 0 &&
    value <= MAX_EPOCH
  );
}

function validate(kind: ExportKind, body: unknown): Response | null {
  if (typeof body !== 'object' || body === null || Array.isArray(body)) {
    return invalid('request body must be a JSON object');
  }
  const members = body as Record<string, unknown>;
  for (const name of Object.keys(members)) {
    if (name === 'path') {
      return invalid('path argument is not supported');
    }
    if (!DECLARED[kind].includes(name)) {
      return invalid(`${name}: unknown`);
    }
  }
  if (typeof members.format !== 'string') {
    return invalid('format: missing');
  }
  if (!FORMATS[kind].includes(members.format)) {
    return invalid('format: not_in_enum');
  }
  if (kind === 'redirect-events' && !isAdmin()) {
    return apiErrorResponse(403, 'not_authorized', 'permission denied');
  }
  if (kind !== 'url-pairs') {
    const { from, to } = members;
    if ((from === undefined) !== (to === undefined)) {
      return invalid('from and to must be supplied together');
    }
    if (from !== undefined) {
      if (!isEpoch(from) || !isEpoch(to)) {
        return invalid('from: out_of_range');
      }
      if (from > to) {
        return invalid('from must not be after to');
      }
      if (to - from > MAX_RANGE) {
        return invalid('range exceeds 366 days');
      }
    }
  }
  return null;
}

/**
 * Answers `POST /exports/{kind}`.
 *
 * @param request The request.
 * @param kind The export type of the route.
 * @returns `202 {id,state}` or the refusal.
 */
export async function exportSubmitResponse(
  request: Request,
  kind: ExportKind,
): Promise<Response> {
  const rejection =
    rejectUnlessAuthorized(request) ?? rejectIfMutationRateLimited();
  if (rejection !== null) {
    return rejection;
  }
  if (new URL(request.url).search !== '') {
    return invalid('query parameters are not accepted on this route');
  }
  const body: unknown = await request.json().catch(() => null);
  const answer = (response: Response): Response => {
    state.submissions.push({ kind, body, status: response.status });
    return response;
  };
  const refusal = validate(kind, body);
  if (refusal !== null) {
    return answer(refusal);
  }
  if (state.busy > 0) {
    state.busy -= 1;
    return answer(apiErrorResponse(503, 'busy', 'busy'));
  }
  const format = (body as { format: string }).format;
  const sample = state.override ??
    MOCK_EXPORT_DATA[kind][format] ?? { rows: 0, data: '' };
  const id = `j-${String(state.nextId)}`;
  state.nextId += 1;
  state.jobs.set(id, {
    id,
    kind,
    format,
    owner: sessionMarker(),
    reads: 0,
    outcome: state.outcome,
    readsBeforeDone: state.readsBeforeDone,
    data: sample.data,
    rows: sample.rows,
  });
  return answer(HttpResponse.json({ id, state: 'queued' }, { status: 202 }));
}

function jobRecord(job: MockJob): Record<string, unknown> {
  const head = { id: job.id, command: COMMANDS[job.kind] };
  if (job.reads <= job.readsBeforeDone) {
    const queued = job.reads === 1 && job.readsBeforeDone > 0;
    return {
      ...head,
      state: queued ? 'queued' : 'running',
      progress: { done: queued ? 0 : job.reads - 1, total: 0 },
      created_at: STAMP,
      ...(queued ? {} : { started_at: STAMP }),
    };
  }
  const tail = { created_at: STAMP, started_at: STAMP, finished_at: STAMP };
  switch (job.outcome) {
    case 'succeeded':
      return {
        ...head,
        state: 'succeeded',
        progress: {
          done: job.rows,
          total: job.kind === 'redirect-events' ? 0 : job.rows,
        },
        result:
          job.kind === 'url-pairs'
            ? { rows: job.rows, path: null, data: job.data }
            : { rows: job.rows, data: job.data },
        ...tail,
      };
    case 'too_large':
      return {
        ...head,
        state: 'failed',
        progress: { done: 1700, total: 0 },
        error: {
          code: 'invalid_field',
          message: 'result too large; narrow the range/filter',
        },
        ...tail,
      };
    case 'failed':
      return {
        ...head,
        state: 'failed',
        progress: { done: 0, total: 0 },
        error: { code: 'internal', message: 'export read error' },
        ...tail,
      };
    case 'cancelled':
      return {
        ...head,
        state: 'cancelled',
        progress: { done: 0, total: 0 },
        error: { code: 'job_cancelled', message: 'job cancelled' },
        ...tail,
      };
  }
}

/**
 * Answers `GET /exports/{id}`.
 *
 * @param request The request.
 * @param id The path parameter.
 * @returns The job record or the refusal.
 */
export function exportJobResponse(request: Request, id: string): Response {
  const rejection = rejectUnlessAuthorized(request) ?? rejectIfRateLimited();
  if (rejection !== null) {
    return rejection;
  }
  if (!/^j-\d+$/.test(id)) {
    return apiErrorResponse(404, 'not_found', 'Route not found');
  }
  const job = state.jobs.get(id);
  if (job === undefined) {
    return apiErrorResponse(404, 'not_found', 'export job not found');
  }
  if (
    job.owner !== sessionMarker() ||
    (job.kind === 'redirect-events' && !isAdmin())
  ) {
    return apiErrorResponse(403, 'not_authorized', 'not authorized');
  }
  job.reads += 1;
  return HttpResponse.json(jobRecord(job));
}

/** The settings a default real server reports to an Admin session. */
export const DEFAULT_MOCK_SETTINGS: SystemSettings = {
  version: '1.0.0',
  backend: {
    metadata: 'sqlite',
    cache: 'none',
    analytics: 'noop',
    rate_limit: 'disabled',
  },
  persistent: true,
  read_only: false,
  shortener: {
    base_domain: 'http://127.0.0.1:47812',
    generated_slug_length: 7,
    default_redirect_type: 'temporary',
    default_expiry_seconds: null,
    allow_private_targets: false,
    analytics_enabled: true,
    max_request_body_bytes: 65536,
    max_request_target_length: 2048,
    request_id_max_length: 64,
  },
  privacy: {
    identity_retention_days: 90,
    audit_retention_days: 365,
    coarse_ip_granularity: 'ipv4_24_ipv6_48',
    fingerprint_provider: 'noop',
    tracking_enabled: false,
    masking: 'coarse',
  },
};

let settings: SystemSettings = DEFAULT_MOCK_SETTINGS;

/** Test-facing controls of the settings mock. */
export const mockSettings = {
  /** Restores {@link DEFAULT_MOCK_SETTINGS}. */
  reset(): void {
    settings = DEFAULT_MOCK_SETTINGS;
  },
  /**
   * Replaces the privacy object's members.
   *
   * @param privacy The members to change.
   */
  setPrivacy(privacy: Partial<SystemSettings['privacy']>): void {
    settings = { ...settings, privacy: { ...settings.privacy, ...privacy } };
  },
};

/**
 * Answers `GET /settings`.
 *
 * @param request The request.
 * @returns The settings, with `read_only` as the caller's role has it.
 */
export function settingsResponse(request: Request): Response {
  const rejection = rejectUnlessAuthorized(request) ?? rejectIfRateLimited();
  if (rejection !== null) {
    return rejection;
  }
  return HttpResponse.json({ ...settings, read_only: !isAdmin() });
}
