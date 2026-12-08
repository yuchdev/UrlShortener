import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { useCallback, useEffect, useMemo, useRef, useState } from 'react';

import type { ApiError } from '../api/apiClient';
import { exportJobKey, fetchExportJob, startExport } from '../api/exportsApi';
import { useAuth } from '../auth/useAuth';
import {
  EXPORT_MAX_POLLS,
  EXPORT_MIME_TYPES,
  exportFileName,
  exportPollDelayMs,
  isTerminalState,
  type ExportFormat,
  type ExportJob,
  type ExportKind,
  type ExportRequest,
  type ExportTicket,
} from '../model/exportJob';
import { saveTextFile } from '../model/saveTextFile';
import { retryRead } from './usePagedQuery';

/** Where an export stands, as the console shows it. */
export type ExportPhase =
  /** Nothing asked yet. */
  | 'idle'
  /** The `POST` is in flight. */
  | 'submitting'
  /** The job was accepted and is being watched. */
  | 'running'
  /** The job succeeded and its file was handed to the browser. */
  | 'succeeded'
  /** The job failed or was cancelled on the server. */
  | 'failed';

/** The file an export produced. */
export interface SavedExport {
  /** Name it was saved under. */
  fileName: string;
  /** Size in bytes. */
  bytes: number;
  /** Number of data rows. */
  rows: number;
}

/** One export at a time: its state and the two things one can do. */
export interface ExportController {
  /** Where the export stands. */
  phase: ExportPhase;
  /**
   * An export is being started or watched: `start` does nothing until it
   * has ended (or a status request has failed).
   */
  busy: boolean;
  /** The latest job record, once one was read. */
  job: ExportJob | undefined;
  /** Failure of the `POST`, if the last one failed. */
  submitError: ApiError | null;
  /** Failure of the latest status request; watching has stopped. */
  pollError: ApiError | null;
  /**
   * The job is still not finished after {@link EXPORT_MAX_POLLS} status
   * answers; watching has stopped until `checkAgain`.
   */
  stalled: boolean;
  /** A status request is in flight. */
  checking: boolean;
  /** The saved file, once the job has succeeded. */
  saved: SavedExport | undefined;
  /**
   * Starts an export. Ignored while `busy`, so a second click cannot
   * start a duplicate.
   */
  start: (request: ExportRequest) => void;
  /** Sends the last request again (after a failed `POST`). */
  retry: () => void;
  /** Asks for the job's status again (after `pollError` / `stalled`). */
  checkAgain: () => void;
  /** Hands the finished file to the browser once more. */
  saveAgain: () => void;
}

interface ActiveExport {
  id: string;
  kind: ExportKind;
  format: ExportFormat;
  /** Built when the job was accepted; the name of the saved file. */
  fileName: string;
}

/**
 * Runs one export: `POST`, then watches the job with a growing delay
 * (`exportPollDelayMs`) until it is finished, then saves `result.data`
 * through a `Blob` under a name built here.
 *
 * Watching stops, and no further request is sent, when
 *  - the job is `succeeded`, `failed` or `cancelled`;
 *  - a status request fails (after the read hooks' one retry of a
 *    transport failure or `5xx`): the failure is reported and the
 *    operator decides (`checkAgain`);
 *  - the component unmounts (the dialog is closed, the page is left);
 *  - the session ends: on sign-out and on a `401` the auth layer removes
 *    every query and mutation, this one included, and the route guard
 *    unmounts the page.
 *
 * The job record - which holds the whole file - lives in the query cache
 * only while it is on screen (`gcTime: 0`); nothing is written to web
 * storage. A failed or cancelled job saves nothing: the server keeps no
 * partial content and neither does the console.
 *
 * @returns The controller.
 */
export function useExportJob(): ExportController {
  const { status } = useAuth();
  const client = useQueryClient();
  const [active, setActive] = useState<ActiveExport | null>(null);
  // Set synchronously on the click that starts an export.
  const starting = useRef(false);
  const lastRequest = useRef<ExportRequest | null>(null);
  // The job whose file was already handed to the browser.
  const savedJob = useRef<string | null>(null);

  const mutation = useMutation<ExportTicket, ApiError, ExportRequest>({
    mutationFn: startExport,
    onSuccess: (ticket, request) => {
      setActive({
        id: ticket.id,
        kind: request.kind,
        format: request.format,
        fileName: exportFileName(request.kind, request.format),
      });
    },
    onSettled: () => {
      starting.current = false;
    },
  });

  const query = useQuery<ExportJob, ApiError>({
    queryKey: exportJobKey(active?.id ?? ''),
    queryFn: ({ signal }) => fetchExportJob(active?.id ?? '', signal),
    enabled: active !== null && status === 'authenticated',
    retry: retryRead,
    // A job record is never "stale": it is re-read on the schedule below.
    staleTime: Number.POSITIVE_INFINITY,
    // Dropped the moment nothing shows it: it holds the whole file.
    gcTime: 0,
    refetchOnWindowFocus: false,
    refetchOnReconnect: false,
    refetchInterval: (current) => {
      const { data, status: queryStatus, dataUpdateCount } = current.state;
      if (
        queryStatus === 'error' ||
        (data !== undefined && isTerminalState(data.state)) ||
        dataUpdateCount >= EXPORT_MAX_POLLS
      ) {
        return false;
      }
      return exportPollDelayMs(dataUpdateCount);
    },
  });

  const job = active === null ? undefined : query.data;
  const pollError = active === null ? null : query.error;
  const finished = job !== undefined && isTerminalState(job.state);
  // Read so that every status answer re-renders (the count itself is not
  // part of the query result).
  void query.dataUpdatedAt;
  const polls =
    active === null
      ? 0
      : (client.getQueryState(exportJobKey(active.id))?.dataUpdateCount ?? 0);
  const stalled =
    active !== null &&
    !finished &&
    pollError === null &&
    polls >= EXPORT_MAX_POLLS;

  const result = job?.state === 'succeeded' ? job.result : undefined;
  const saved = useMemo<SavedExport | undefined>(
    () =>
      active === null || result === undefined
        ? undefined
        : {
            fileName: active.fileName,
            bytes: new Blob([result.data]).size,
            rows: result.rows,
          },
    [active, result],
  );

  const save = useCallback(() => {
    if (active !== null && result !== undefined) {
      saveTextFile(active.fileName, EXPORT_MIME_TYPES[active.format], result.data);
    }
  }, [active, result]);

  // Once per finished job: hand the file to the browser.
  useEffect(() => {
    if (active !== null && result !== undefined && savedJob.current !== active.id) {
      savedJob.current = active.id;
      save();
    }
  }, [active, result, save]);

  let phase: ExportPhase;
  if (mutation.isPending) {
    phase = 'submitting';
  } else if (active === null) {
    phase = 'idle';
  } else if (job?.state === 'succeeded') {
    phase = 'succeeded';
  } else if (finished) {
    phase = 'failed';
  } else {
    phase = 'running';
  }
  const busy =
    phase === 'submitting' || (phase === 'running' && pollError === null && !stalled);

  const { mutate, reset } = mutation;
  const start = useCallback(
    (request: ExportRequest) => {
      if (starting.current || busy) {
        return;
      }
      starting.current = true;
      lastRequest.current = request;
      setActive(null);
      reset();
      mutate(request);
    },
    [busy, mutate, reset],
  );

  const retry = useCallback(() => {
    if (lastRequest.current !== null) {
      start(lastRequest.current);
    }
  }, [start]);

  const { refetch } = query;
  const checkAgain = useCallback(() => {
    if (active !== null) {
      void refetch();
    }
  }, [active, refetch]);

  return {
    phase,
    busy,
    job,
    submitError: mutation.error,
    pollError,
    stalled,
    checking: active !== null && query.isFetching,
    saved,
    start,
    retry,
    checkAgain,
    saveAgain: save,
  };
}
