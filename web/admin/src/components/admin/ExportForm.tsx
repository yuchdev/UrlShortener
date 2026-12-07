import { useId, useState } from 'react';

import { describeExportError } from '../../api/exportsApi';
import { useAuth } from '../../auth/useAuth';
import { useDateRange } from '../../hooks/useDateRange';
import { useExportJob, type ExportController } from '../../hooks/useExportJob';
import type { DateRangeState } from '../../model/analytics';
import {
  EXPORT_FORMAT_LABELS,
  EXPORT_FORMATS,
  EXPORT_KIND_INFO,
  EXPORT_KINDS,
  EXPORT_LIMITS,
  formatByteSize,
  isOverCapFailure,
  type ExportFormat,
  type ExportKind,
  type ExportLinkFilters,
  type ExportRequest,
} from '../../model/exportJob';
import { parseEnumParam } from '../../model/searchParams';
import { isValidSlug } from '../../model/urlPairs';
import { TIME_RANGE_OPTIONS } from '../layout/TopBar';
import { ActionError } from '../ui/ActionError';
import { Button } from '../ui/Button';
import { Input } from '../ui/Input';
import { Spinner } from '../ui/Spinner';
import { UntrustedText } from '../ui/UntrustedText';

/** What an export control exports. */
export interface ExportOptions {
  /**
   * The export types to offer, in order. A type the viewer's role does
   * not include is never offered, whatever is listed here.
   */
  kinds: readonly ExportKind[];
  /**
   * Restricts analytics and redirect-event exports to this link; the form
   * then shows the link instead of asking for one.
   */
  slug?: string;
  /** The current filters of a link list, for a URL-pairs export. */
  linkFilters?: ExportLinkFilters;
}

/** State of one export form. */
export interface ExportFormState {
  /** The types this viewer may choose from. */
  kinds: readonly ExportKind[];
  /** The chosen type; `undefined` when the viewer may export nothing. */
  kind: ExportKind | undefined;
  /** Chooses a type. */
  setKind: (kind: ExportKind) => void;
  /** The chosen format (always one the type accepts). */
  format: ExportFormat;
  /** Chooses a format. */
  setFormat: (format: ExportFormat) => void;
  /** The link field's text. */
  slugText: string;
  /** Edits the link field. */
  setSlugText: (text: string) => void;
  /** What is wrong with the link field, shown after a refused start. */
  slugError: string | undefined;
  /** The fixed link, if the control was mounted for one. */
  fixedSlug: string | undefined;
  /** Filters of a URL-pairs export. */
  linkFilters: ExportLinkFilters | undefined;
  /** The global time-range selection. */
  dateRange: DateRangeState;
  /** The export itself. */
  controller: ExportController;
  /** Validates the form and starts the export. */
  submit: () => void;
}

const SLUG_ERROR =
  'Not a short code: 3 to 64 letters, digits, "-" or "_", starting with ' +
  'a letter or digit.';

/**
 * State of an export form: the type (only those the viewer's
 * `permissions[]` include - `exports:create_raw`, which `auth.me` lists
 * for the Admin role alone, for raw redirect events), the format, an
 * optional link, and the job.
 *
 * The time range is the console's global one (`useDateRange`), resolved
 * when the export is started, so a rolling preset ends at that moment.
 * It is always within the server's 366-day cap.
 *
 * @param options What the control exports.
 * @returns The form state.
 */
export function useExportForm(options: ExportOptions): ExportFormState {
  const { hasPermission } = useAuth();
  const { dateRange, resolve } = useDateRange();
  const controller = useExportJob();
  const kinds = EXPORT_KINDS.filter(
    (candidate) =>
      options.kinds.includes(candidate) &&
      hasPermission(EXPORT_KIND_INFO[candidate].permission),
  );
  const [chosenKind, setChosenKind] = useState<ExportKind | undefined>(
    options.kinds[0],
  );
  const [chosenFormat, setChosenFormat] = useState<ExportFormat>('csv');
  const [slugText, setSlugTextState] = useState('');
  const [slugError, setSlugError] = useState<string>();

  const kind =
    chosenKind !== undefined && kinds.includes(chosenKind)
      ? chosenKind
      : kinds[0];
  const formats = kind === undefined ? [] : EXPORT_KIND_INFO[kind].formats;
  const format = formats.includes(chosenFormat)
    ? chosenFormat
    : (formats[0] ?? 'csv');

  const submit = () => {
    if (kind === undefined || controller.busy) {
      return;
    }
    const info = EXPORT_KIND_INFO[kind];
    let slug = options.slug;
    if (info.bySlug && slug === undefined) {
      const typed = slugText.trim();
      if (typed !== '' && !isValidSlug(typed)) {
        setSlugError(SLUG_ERROR);
        return;
      }
      slug = typed === '' ? undefined : typed;
    }
    let request: ExportRequest;
    if (kind === 'url-pairs') {
      request = { kind, format, filters: options.linkFilters };
    } else {
      // Resolved now: a rolling preset ends at the moment of the request.
      const { from, to, bucket } = resolve();
      request =
        kind === 'analytics'
          ? { kind, format, from, to, bucket, slug }
          : { kind, format, from, to, slug };
    }
    controller.start(request);
  };

  return {
    kinds,
    kind,
    setKind: setChosenKind,
    format,
    setFormat: setChosenFormat,
    slugText,
    setSlugText: (text) => {
      setSlugTextState(text);
      setSlugError(undefined);
    },
    slugError,
    fixedSlug: options.slug,
    linkFilters: options.linkFilters,
    dateRange,
    controller,
    submit,
  };
}

const SELECT_CLASS =
  'rounded-md border border-slate-300 bg-white px-3 py-2 text-sm ' +
  'text-slate-900 focus-visible:outline-2 focus-visible:outline-offset-1 ' +
  'focus-visible:outline-sky-600';

const LABEL_CLASS = 'text-sm font-medium text-slate-700';

/** The selection in the operator's words. */
function describeRange(dateRange: DateRangeState): string {
  if (dateRange.kind === 'custom') {
    return `${dateRange.from} to ${dateRange.to}`;
  }
  return (
    TIME_RANGE_OPTIONS.find((option) => option.value === dateRange.preset)
      ?.label ?? dateRange.preset
  );
}

const FILTER_LABELS: readonly [keyof ExportLinkFilters, string][] = [
  ['status', 'status'],
  ['q', 'search'],
  ['tag', 'tag'],
  ['campaign', 'campaign'],
];

/** What an export covers, as read-only text. */
function Scope({ form }: { form: ExportFormState }) {
  const { kind, dateRange, fixedSlug, linkFilters } = form;
  if (kind === undefined) {
    return null;
  }
  if (kind === 'url-pairs') {
    const active = FILTER_LABELS.filter(
      ([field]) => (linkFilters?.[field] ?? '') !== '',
    );
    return (
      <p data-testid="export-scope" className="text-sm text-slate-700">
        <span className="font-medium">Links:</span>{' '}
        {active.length === 0 ? (
          'all active links'
        ) : (
          <>
            the current list filters (
            {active.map(([field, label], index) => (
              <span key={field}>
                {index > 0 && ', '}
                {label}: <UntrustedText truncate={false} value={linkFilters?.[field] ?? ''} />
              </span>
            ))}
            )
          </>
        )}
      </p>
    );
  }
  return (
    <p data-testid="export-scope" className="text-sm text-slate-700">
      <span className="font-medium">Date range:</span> {describeRange(dateRange)}
      {kind === 'analytics' && `, one row per ${dateRange.bucket}`}
      {fixedSlug !== undefined && (
        <>
          {' · '}
          <span className="font-medium">Link:</span>{' '}
          <span className="font-mono">{fixedSlug}</span>
        </>
      )}
    </p>
  );
}

/** Props of {@link ExportFields} and {@link ExportProgress}. */
export interface ExportFormProps {
  /** From {@link useExportForm}. */
  form: ExportFormState;
}

/**
 * The fields of an export: type, format, what it covers and - where the
 * command takes one and none is fixed - an optional link. There is no
 * file-path field and no full-IP option: the server offers neither.
 *
 * While an export is being started or watched the choices are kept as
 * they are (the selects ignore changes).
 */
export function ExportFields({ form }: ExportFormProps) {
  const kindId = useId();
  const formatId = useId();
  const { kind, kinds, controller } = form;
  if (kind === undefined) {
    return (
      <p className="text-sm text-slate-700">
        Your role does not include exports.
      </p>
    );
  }
  const info = EXPORT_KIND_INFO[kind];
  const locked = controller.busy;

  return (
    <div className="flex flex-col gap-3">
      {kinds.length > 1 && (
        <div className="flex flex-col gap-1">
          <label htmlFor={kindId} className={LABEL_CLASS}>
            What to export
          </label>
          <select
            id={kindId}
            className={SELECT_CLASS}
            value={kind}
            onChange={(event) => {
              const next = parseEnumParam(event.target.value, EXPORT_KINDS);
              if (!locked && next !== undefined && kinds.includes(next)) {
                form.setKind(next);
              }
            }}
          >
            {kinds.map((value) => (
              <option key={value} value={value}>
                {EXPORT_KIND_INFO[value].label}
              </option>
            ))}
          </select>
        </div>
      )}
      <p className="text-sm text-slate-700">
        {kinds.length === 1 && (
          <span className="font-medium">{info.label}. </span>
        )}
        {info.description}
      </p>
      <div className="flex flex-col gap-1">
        <label htmlFor={formatId} className={LABEL_CLASS}>
          Format
        </label>
        <select
          id={formatId}
          className={SELECT_CLASS}
          value={form.format}
          onChange={(event) => {
            const next = parseEnumParam(event.target.value, EXPORT_FORMATS);
            if (!locked && next !== undefined && info.formats.includes(next)) {
              form.setFormat(next);
            }
          }}
        >
          {info.formats.map((value) => (
            <option key={value} value={value}>
              {EXPORT_FORMAT_LABELS[value]}
            </option>
          ))}
        </select>
      </div>
      <Scope form={form} />
      {info.bySlug && form.fixedSlug === undefined && (
        <Input
          label="Link (optional)"
          name="export-slug"
          type="text"
          autoComplete="off"
          autoCapitalize="none"
          autoCorrect="off"
          spellCheck={false}
          readOnly={locked}
          value={form.slugText}
          error={form.slugError}
          hint="Short code of one link; leave empty for all links."
          onChange={(event) => {
            form.setSlugText(event.target.value);
          }}
        />
      )}
      <p className="text-xs text-slate-600">
        Limits: at most {EXPORT_LIMITS.rangeDays} days,{' '}
        {EXPORT_LIMITS.eventRows.toLocaleString('en-US')} redirect events or{' '}
        {EXPORT_LIMITS.analyticsRows.toLocaleString('en-US')} analytics rows,
        and 1 MiB per file. An export over a limit fails as a whole - there
        is never a partial file.
      </p>
    </div>
  );
}

function rowsText(count: number): string {
  return count === 1 ? '1 row' : `${count.toLocaleString('en-US')} rows`;
}

const ALERT_CLASS =
  'flex flex-col gap-1 rounded-lg border border-red-200 bg-red-50 px-4 py-3 ' +
  'text-sm text-red-900';

/**
 * Where the export stands: starting, queued or running (with the rows
 * written so far), finished (rows, size and the name of the saved file,
 * with "Save again"), or what went wrong and what to do about it.
 *
 * A failed job never offers a file. The server's `error.message` of a
 * failed job is shown as text; it is value-free by contract.
 */
export function ExportProgress({ form }: ExportFormProps) {
  const { controller, kind } = form;
  const { phase, job, submitError, pollError, stalled, saved } = controller;

  if (phase === 'submitting') {
    return (
      <div className="flex items-center gap-2 text-sm text-slate-700">
        <Spinner label="Starting export" />
        <span aria-hidden="true">Starting export…</span>
      </div>
    );
  }
  if (submitError !== null && phase === 'idle') {
    return (
      <ActionError
        summary="Starting the export failed"
        error={submitError}
        describe={(error) => describeExportError(error, 'start')}
        onRetry={controller.retry}
      />
    );
  }
  if (pollError !== null) {
    const described = describeExportError(pollError, 'status');
    return (
      <div role="alert" className={ALERT_CLASS}>
        <p className="font-semibold">{described.title}</p>
        <p>{described.message}</p>
        <p className="text-xs">
          Code: <code className="font-mono">{pollError.code}</code>
          {described.requestId !== undefined && (
            <>
              {' · '}Request ID:{' '}
              <code className="font-mono">{described.requestId}</code>
            </>
          )}
        </p>
        {described.retryable && (
          <div className="mt-1">
            <Button
              variant="secondary"
              size="sm"
              aria-disabled={controller.checking}
              onClick={() => {
                if (!controller.checking) {
                  controller.checkAgain();
                }
              }}
            >
              Check again
            </Button>
          </div>
        )}
      </div>
    );
  }
  if (phase === 'running') {
    const done = job?.progress.done ?? 0;
    const total = job?.progress.total ?? 0;
    let text: string;
    if (job === undefined || job.state === 'queued') {
      text = 'Export accepted: waiting in the queue…';
    } else if (total > 0) {
      text = `Export running: ${done.toLocaleString('en-US')} of ${rowsText(total)}…`;
    } else {
      text = `Export running: ${rowsText(done)} so far…`;
    }
    return (
      <div className="flex flex-col gap-2 text-sm text-slate-700">
        <div className="flex items-center gap-2">
          {!stalled && <Spinner label="Export in progress" />}
          <p role="status" data-testid="export-status">
            {stalled
              ? 'The export is still running on the server. The console has stopped checking by itself.'
              : text}
          </p>
        </div>
        {stalled && (
          <div>
            <Button variant="secondary" size="sm" onClick={controller.checkAgain}>
              Check again
            </Button>
          </div>
        )}
      </div>
    );
  }
  if (phase === 'succeeded' && saved !== undefined) {
    return (
      <div className="flex flex-col gap-2 rounded-lg border border-emerald-200 bg-emerald-50 px-4 py-3 text-sm text-emerald-950">
        <p role="status" data-testid="export-status">
          Export finished: {rowsText(saved.rows)}, {formatByteSize(saved.bytes)}.
          Saved as <span className="font-mono">{saved.fileName}</span>.
        </p>
        <div>
          <Button variant="secondary" size="sm" onClick={controller.saveAgain}>
            Save again
          </Button>
        </div>
      </div>
    );
  }
  if (phase === 'failed' && job?.error !== undefined) {
    const overCap = isOverCapFailure(job.error);
    const cancelled = job.state === 'cancelled';
    let title = 'Export failed';
    if (overCap) {
      title = 'Export too large';
    } else if (cancelled) {
      title = 'Export cancelled';
    }
    return (
      <div role="alert" className={ALERT_CLASS}>
        <p className="font-semibold">{title}</p>
        {overCap && (
          <>
            <p>
              The result is over a server limit (
              {EXPORT_LIMITS.eventRows.toLocaleString('en-US')} redirect
              events, {EXPORT_LIMITS.analyticsRows.toLocaleString('en-US')}{' '}
              analytics rows, or 1 MiB per file), so nothing was saved:
              there is no partial file.
            </p>
            <p>
              {kind === undefined
                ? 'Narrow the export, then start it again.'
                : `${EXPORT_KIND_INFO[kind].narrowHint} Then start the export again.`}
            </p>
          </>
        )}
        {!overCap && (
          <p>
            {cancelled
              ? 'The export was cancelled on the server. Nothing was saved.'
              : 'The server could not finish this export. Nothing was saved. Start it again; if it keeps failing, quote the code below.'}
          </p>
        )}
        <p className="text-xs">
          Code: <code className="font-mono">{job.error.code}</code>
          {' · '}
          <UntrustedText truncate={false} value={job.error.message} />
        </p>
      </div>
    );
  }
  return null;
}
