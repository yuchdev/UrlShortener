import type { ReactNode, RefObject } from 'react';

import { roleLabel } from '../../model/auth';
import type { ConsoleUserRole } from '../../model/consoleUser';
import { ConfirmDialog } from '../ui/ConfirmDialog';

/** What every console-user dialog needs from the page. */
export interface ConsoleUserDialogProps {
  /** The user the action targets; named in the dialog. */
  username: string;
  /** The target is the signed-in user. */
  self: boolean;
  /** The request is in flight. */
  pending: boolean;
  /** Failure of the last attempt, already rendered. */
  error?: ReactNode;
  /** Closes without sending anything. */
  onCancel: () => void;
  /** The control that opened the dialog. */
  returnFocus: HTMLElement | null;
  /** Focus target when that control is gone after the list refreshed. */
  fallbackFocus?: RefObject<HTMLElement | null>;
}

function Name({ username }: { username: string }) {
  return <strong className="font-mono">{username}</strong>;
}

function SelfWarning({ children }: { children: ReactNode }) {
  return (
    <p className="mt-2 rounded-md border border-amber-300 bg-amber-50 px-3 py-2 font-medium text-amber-950">
      {children}
    </p>
  );
}

/** Props of {@link DisableUserDialog}. */
export interface DisableUserDialogProps extends ConsoleUserDialogProps {
  /** `disable`, or `enable` (the same confirmation pattern). */
  action: 'disable' | 'enable';
  /** Sends the request. */
  onConfirm: () => void;
}

/**
 * Confirmation step of disabling - and, in the same pattern, re-enabling -
 * a console user (T-195): names the user, sends nothing until confirmed,
 * cannot be submitted twice, and stays open with the error when the
 * server refuses. Disabling one's own account says plainly that it signs
 * the operator out.
 */
export function DisableUserDialog({
  username,
  self,
  action,
  pending,
  error,
  onConfirm,
  onCancel,
  returnFocus,
  fallbackFocus,
}: DisableUserDialogProps) {
  const disabling = action === 'disable';
  return (
    <ConfirmDialog
      title={disabling ? 'Disable this user?' : 'Enable this user?'}
      confirmLabel={disabling ? 'Disable user' : 'Enable user'}
      pendingLabel={disabling ? 'Disabling…' : 'Enabling…'}
      confirmVariant={disabling ? 'danger' : 'primary'}
      pending={pending}
      error={error}
      onConfirm={onConfirm}
      onCancel={onCancel}
      returnFocus={returnFocus}
      fallbackFocus={fallbackFocus}
    >
      {disabling ? (
        <p>
          The console user <Name username={username} /> will be signed out
          everywhere and will not be able to sign in until the account is
          enabled again. Nothing is deleted.
        </p>
      ) : (
        <p>
          The console user <Name username={username} /> will be able to sign
          in again with the current password. No earlier session is
          restored.
        </p>
      )}
      {disabling && self && (
        <SelfWarning>
          This is your own account: this will sign you out, and you will not
          be able to sign in again until another admin enables it.
        </SelfWarning>
      )}
    </ConfirmDialog>
  );
}

/** Props of {@link ChangeRoleDialog}. */
export interface ChangeRoleDialogProps extends ConsoleUserDialogProps {
  /** The role the user will have. */
  newRole: ConsoleUserRole;
  /** Sends the request. */
  onConfirm: () => void;
}

/**
 * Confirmation step of a role change (`PATCH /console-users/{username}`
 * with `{role}`): names the user and the new role, and - when an admin
 * demotes their own account - says that admin access is lost.
 */
export function ChangeRoleDialog({
  username,
  self,
  newRole,
  pending,
  error,
  onConfirm,
  onCancel,
  returnFocus,
  fallbackFocus,
}: ChangeRoleDialogProps) {
  const promoting = newRole === 'admin';
  return (
    <ConfirmDialog
      title="Change this user's role?"
      confirmLabel={`Make ${roleLabel(newRole)}`}
      pendingLabel="Changing role…"
      confirmVariant={promoting ? 'danger' : 'primary'}
      pending={pending}
      error={error}
      onConfirm={onConfirm}
      onCancel={onCancel}
      returnFocus={returnFocus}
      fallbackFocus={fallbackFocus}
    >
      <p>
        The console user <Name username={username} /> will get the role{' '}
        <strong>{roleLabel(newRole)}</strong>
        {promoting
          ? ': full access, including managing console users and reading the audit log.'
          : ': viewing only, with no changes, no user management and no audit log.'}{' '}
        Their current sessions are signed out.
      </p>
      {self && !promoting && (
        <SelfWarning>
          This is your own account: you will lose admin access and be signed
          out. Only another admin can give it back.
        </SelfWarning>
      )}
    </ConfirmDialog>
  );
}
