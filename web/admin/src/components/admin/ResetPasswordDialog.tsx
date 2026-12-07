import { useRef, type KeyboardEvent } from 'react';

import { ConfirmDialog } from '../ui/ConfirmDialog';
import type { ConsoleUserDialogProps } from './DisableUserDialog';
import { PasswordFields, usePasswordFields } from './PasswordFields';

/** Props of {@link ResetPasswordDialog}. */
export interface ResetPasswordDialogProps extends ConsoleUserDialogProps {
  /**
   * Sends the request.
   *
   * @param password The new password, exactly as typed.
   * @param onSettled Call it the moment the server has answered, whatever
   *   the answer: the dialog then forgets the password.
   */
  onSubmit: (password: string, onSettled: () => void) => void;
}

/**
 * Sets a new password for a console user (`POST
 * /console-users/{username}/reset-password` with `{password}`).
 *
 * Names the user; says that every session of that user is signed out -
 * and, for one's own account, that this includes the current one. The
 * password is typed twice, checked for its byte length, and held only in
 * this dialog's state until the request settles (see
 * `usePasswordFields`). There is no generated password and nothing to
 * copy: the operator passes the new password on out of band.
 */
export function ResetPasswordDialog({
  username,
  self,
  pending,
  error,
  onSubmit,
  onCancel,
  returnFocus,
  fallbackFocus,
}: ResetPasswordDialogProps) {
  const fields = usePasswordFields();
  const firstField = useRef<HTMLInputElement>(null);

  const submit = () => {
    if (pending || !fields.validate()) {
      return;
    }
    onSubmit(fields.password, fields.clear);
  };

  const handleKeyDown = (event: KeyboardEvent<HTMLDivElement>) => {
    if (event.key === 'Enter' && event.target instanceof HTMLInputElement) {
      event.preventDefault();
      submit();
    }
  };

  return (
    <ConfirmDialog
      title="Reset this user's password?"
      confirmLabel="Reset password"
      pendingLabel="Resetting…"
      pending={pending}
      error={error}
      onConfirm={submit}
      onCancel={onCancel}
      returnFocus={returnFocus}
      fallbackFocus={fallbackFocus}
      initialFocus={firstField}
      extra={
        <div className="flex flex-col gap-3" onKeyDown={handleKeyDown}>
          <PasswordFields
            state={fields}
            pending={pending}
            label="New password"
            inputRef={firstField}
          />
        </div>
      }
    >
      <p>
        Set a new password for the console user{' '}
        <strong className="font-mono">{username}</strong>. Every session of
        this user is signed out, and the old password stops working.
      </p>
      {self && (
        <p className="mt-2 rounded-md border border-amber-300 bg-amber-50 px-3 py-2 font-medium text-amber-950">
          This is your own account: this will sign you out. Sign in again
          with the new password.
        </p>
      )}
    </ConfirmDialog>
  );
}
