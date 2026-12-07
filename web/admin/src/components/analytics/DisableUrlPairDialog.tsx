import type { ReactNode, RefObject } from 'react';

import { ConfirmDialog } from '../ui/ConfirmDialog';

/** Props of {@link DisableUrlPairDialog}. */
export interface DisableUrlPairDialogProps {
  /** Slug of the link about to be disabled; named in the dialog. */
  slug: string;
  /** The request is in flight. */
  pending: boolean;
  /** Failure of the last attempt, already rendered. */
  error?: ReactNode;
  /** Sends the request. */
  onConfirm: () => void;
  /** Closes without sending anything. */
  onCancel: () => void;
  /** The control that opened the dialog. */
  returnFocus: HTMLElement | null;
  /** Focus target when that control is gone after the list refreshed. */
  fallbackFocus?: RefObject<HTMLElement | null>;
}

/**
 * Confirmation step of the disable action (T-165): names the slug, sends
 * nothing until confirmed, cannot be submitted twice, and stays open -
 * showing the error - when the server refuses.
 */
export function DisableUrlPairDialog({
  slug,
  pending,
  error,
  onConfirm,
  onCancel,
  returnFocus,
  fallbackFocus,
}: DisableUrlPairDialogProps) {
  return (
    <ConfirmDialog
      title="Disable this link?"
      confirmLabel="Disable link"
      pendingLabel="Disabling…"
      pending={pending}
      error={error}
      onConfirm={onConfirm}
      onCancel={onCancel}
      returnFocus={returnFocus}
      fallbackFocus={fallbackFocus}
    >
      <p>
        The short link <strong className="font-mono">{slug}</strong> will stop
        redirecting until it is enabled again. Nothing is deleted.
      </p>
    </ConfirmDialog>
  );
}
