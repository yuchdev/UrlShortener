import type { RefObject } from 'react';

import { PrivacyNotice } from '../privacy/PrivacyNotice';
import { ConfirmDialog } from '../ui/ConfirmDialog';
import {
  ExportFields,
  ExportProgress,
  useExportForm,
  type ExportOptions,
} from './ExportForm';

/** Props of {@link ExportDialog}. */
export interface ExportDialogProps extends ExportOptions {
  /** Closes the dialog. Watching a running export stops with it. */
  onClose: () => void;
  /** The control that opened the dialog. */
  returnFocus: HTMLElement | null;
  /** Focus target should that control be gone. */
  fallbackFocus?: RefObject<HTMLElement | null>;
}

/**
 * Starts an export from the page the operator is on and follows it to
 * the saved file.
 *
 * Generic: it is given the export types and the page's current filters,
 * not a page-specific payload. The raw `redirect-events` type is offered
 * only to a viewer whose `permissions[]` include `exports:create_raw` (a
 * hint - the server refuses the request and the result read regardless).
 *
 * "Start export" sends one `POST`; the dialog then asks for the job's
 * status with a growing delay until it has ended, and saves the result
 * through a `Blob`. While an export is being started or watched the
 * button ignores further presses, so a second click cannot start a
 * duplicate. The dialog can be closed at any time except during the
 * `POST` itself; closing stops the watching (the job may still finish on
 * the server, unread).
 */
export function ExportDialog({
  onClose,
  returnFocus,
  fallbackFocus,
  ...options
}: ExportDialogProps) {
  const form = useExportForm(options);
  const { controller } = form;
  const ended =
    controller.phase === 'succeeded' || controller.phase === 'failed';

  return (
    <ConfirmDialog
      title="Export data"
      confirmLabel={ended ? 'Export again' : 'Start export'}
      pendingLabel="Starting…"
      confirmVariant="primary"
      pending={controller.phase === 'submitting'}
      confirmDisabled={controller.busy || form.kind === undefined}
      cancelLabel={controller.phase === 'idle' ? 'Cancel' : 'Close'}
      onConfirm={form.submit}
      onCancel={onClose}
      returnFocus={returnFocus}
      fallbackFocus={fallbackFocus}
      extra={
        <div className="flex flex-col gap-3">
          <ExportFields form={form} />
          <ExportProgress form={form} />
          <PrivacyNotice />
        </div>
      }
    >
      <p>
        The server prepares the file and the browser saves it to your
        download folder. Nothing is stored on the server.
      </p>
    </ConfirmDialog>
  );
}
