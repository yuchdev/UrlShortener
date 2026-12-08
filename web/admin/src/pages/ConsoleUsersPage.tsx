import { useId, useMemo, useRef, useState } from 'react';

import type { ApiError } from '../api/apiClient';
import {
  createConsoleUser,
  describeConsoleUserError,
  resetConsoleUserPassword,
  setConsoleUserEnabled,
  setConsoleUserRole,
  type ConsoleUserOperation,
} from '../api/consoleUsersApi';
import type { SignOutNotice } from '../auth/signOutNotice';
import { useAuth } from '../auth/useAuth';
import {
  AdminOnlyPage,
  isAccessDenied,
  useReportDenied,
} from '../components/admin/AdminOnlyPage';
import { CreateConsoleUserDialog } from '../components/admin/CreateConsoleUserDialog';
import {
  ChangeRoleDialog,
  DisableUserDialog,
} from '../components/admin/DisableUserDialog';
import { ResetPasswordDialog } from '../components/admin/ResetPasswordDialog';
import { RoleBadge } from '../components/admin/RoleBadge';
import { ServerTimestamp } from '../components/analytics/ServerTimestamp';
import { StatusBadge } from '../components/analytics/StatusBadge';
import {
  PaginatedTable,
  type TableColumn,
} from '../components/tables/PaginatedTable';
import { ActionError } from '../components/ui/ActionError';
import { Button } from '../components/ui/Button';
import { UntrustedText } from '../components/ui/UntrustedText';
import {
  useConsoleUserRequests,
  useConsoleUsers,
  type ConsoleUserRequestOptions,
} from '../hooks/useConsoleUsers';
import { roleLabel } from '../model/auth';
import {
  CONSOLE_USER_PAGINATION,
  isValidUsername,
  otherRole,
  soleActiveAdmin,
  type ConsoleUser,
} from '../model/consoleUser';
import { toDisplayText } from '../model/displayText';

/** The dialog that is open, with the control that opened it. */
type OpenDialog =
  | { kind: 'create'; trigger: HTMLElement }
  | {
      kind: 'reset_password' | 'set_role' | 'disable' | 'enable';
      user: ConsoleUser;
      trigger: HTMLElement;
    };

interface Failure {
  operation: ConsoleUserOperation;
  username: string;
  error: ApiError;
}

const OPERATION_TEXT: Readonly<Record<ConsoleUserOperation, string>> = {
  create: 'Creating user',
  set_role: 'Changing the role of',
  reset_password: 'Resetting the password of',
  disable: 'Disabling user',
  enable: 'Enabling user',
};

function getRowId(user: ConsoleUser): string {
  return user.username;
}

function StatusCell({ status }: { status: string }) {
  if (status === 'active') {
    return <StatusBadge tone="success">Active</StatusBadge>;
  }
  if (status === 'disabled') {
    return <StatusBadge>Disabled</StatusBadge>;
  }
  return <StatusBadge>{toDisplayText(status)}</StatusBadge>;
}

interface ContentProps {
  /** Reports a `403 not_authorized`; see `AdminOnlyPage`. */
  onDenied: () => void;
}

function ConsoleUsersContent({ onDenied }: ContentProps) {
  const { user: me } = useAuth();
  const { pagination, query } = useConsoleUsers();
  const requests = useConsoleUserRequests();
  const [dialog, setDialog] = useState<OpenDialog | null>(null);
  const [failure, setFailure] = useState<Failure | null>(null);
  const [announcement, setAnnouncement] = useState('');
  const statusRef = useRef<HTMLParagraphElement>(null);
  const guardNoteId = useId();
  const { data, error, isFetching, refetch } = query;
  const { pending } = requests;
  const myName = me?.username;

  useReportDenied(error, onDenied);

  // Known only when this page holds every user; the server decides anyway.
  const lastAdmin =
    data === undefined ? undefined : soleActiveAdmin(data.items, data.total);

  const columns = useMemo<readonly TableColumn<ConsoleUser>[]>(
    () => [
      {
        id: 'username',
        header: 'Username',
        hideable: false,
        cell: (user) => (
          <span className="inline-flex items-center gap-2">
            <UntrustedText value={user.username} className="font-mono" />
            {user.username === myName && <StatusBadge tone="info">You</StatusBadge>}
          </span>
        ),
      },
      {
        id: 'role',
        header: 'Role',
        cell: (user) => <RoleBadge role={user.role} />,
      },
      {
        id: 'created_at',
        header: 'Created At',
        cell: (user) => <ServerTimestamp value={user.created_at} />,
      },
      {
        id: 'last_login_at',
        header: 'Last Login',
        cell: (user) => <ServerTimestamp value={user.last_login_at} />,
      },
      {
        id: 'status',
        header: 'Status',
        cell: (user) => <StatusCell status={user.status} />,
      },
    ],
    [myName],
  );

  const open = (next: OpenDialog) => {
    if (pending) {
      return;
    }
    setFailure(null);
    setAnnouncement('');
    setDialog(next);
  };

  const close = () => {
    setDialog(null);
    setFailure(null);
  };

  /**
   * Sends one request for the open dialog. Nothing on screen changes
   * before the server has confirmed and the list has been refetched.
   */
  const run = (
    operation: ConsoleUserOperation,
    username: string,
    done: string,
    options: Pick<
      ConsoleUserRequestOptions,
      'send' | 'secret' | 'onSettled' | 'signOut'
    >,
  ) => {
    setFailure(null);
    setAnnouncement('');
    requests.run({
      ...options,
      onSuccess: () => {
        setDialog(null);
        setAnnouncement(done);
      },
      onError: (refused) => {
        if (isAccessDenied(refused)) {
          onDenied();
          return;
        }
        setFailure({ operation, username, error: refused });
      },
    });
  };

  const failureNode =
    failure === null ? undefined : (
      <ActionError
        summary={`${OPERATION_TEXT[failure.operation]} ${failure.username} failed`}
        error={failure.error}
        describe={(refused) =>
          describeConsoleUserError(failure.operation, refused)
        }
      />
    );

  const rowActions = (user: ConsoleUser) => {
    // A name outside the grammar never becomes a request path.
    if (!isValidUsername(user.username)) {
      return null;
    }
    const name = user.username;
    const active = user.status === 'active';
    const guarded = name === lastAdmin;
    const action = (
      kind: Exclude<OpenDialog['kind'], 'create'>,
      text: string,
      label: string,
      blocked: boolean,
      danger = false,
    ) => (
      <Button
        variant={danger ? 'danger' : 'secondary'}
        size="sm"
        aria-label={label}
        aria-haspopup="dialog"
        aria-disabled={pending || blocked}
        aria-describedby={blocked ? guardNoteId : undefined}
        onClick={(event) => {
          if (!pending && !blocked) {
            open({ kind, user, trigger: event.currentTarget });
          }
        }}
      >
        {text}
      </Button>
    );
    return (
      <span className="inline-flex flex-col items-end gap-1 align-middle">
        <span className="inline-flex items-center gap-1">
          {action(
            'set_role',
            `Make ${roleLabel(otherRole(user.role))}`,
            `Change role of ${name} to ${roleLabel(otherRole(user.role))}`,
            guarded && user.role === 'admin',
          )}
          {action(
            'reset_password',
            'Reset password',
            `Reset password of ${name}`,
            false,
          )}
          {active
            ? action('disable', 'Disable', `Disable ${name}`, guarded, true)
            : action('enable', 'Enable', `Enable ${name}`, false)}
        </span>
        {guarded && (
          <span id={guardNoteId} className="text-xs text-slate-600">
            The only active admin cannot be disabled or demoted.
          </span>
        )}
      </span>
    );
  };

  const selfNotice = (username: string, notice: SignOutNotice) =>
    username === myName ? notice : undefined;

  return (
    <div className="flex flex-col gap-4">
      <div className="flex flex-wrap items-center gap-3">
        <h1 className="text-xl font-semibold text-slate-900">Console Users</h1>
        <div className="ml-auto flex items-center gap-2">
          <Button
            variant="secondary"
            size="sm"
            aria-disabled={isFetching}
            onClick={() => {
              if (!isFetching) {
                void refetch();
              }
            }}
          >
            Refresh
          </Button>
          <Button
            size="sm"
            aria-haspopup="dialog"
            aria-disabled={pending}
            onClick={(event) => {
              open({ kind: 'create', trigger: event.currentTarget });
            }}
          >
            Create user
          </Button>
        </div>
      </div>
      <p
        ref={statusRef}
        tabIndex={-1}
        role="status"
        aria-live="polite"
        data-testid="console-user-status"
        className={
          announcement === ''
            ? 'sr-only'
            : 'rounded-lg border border-emerald-200 bg-emerald-50 px-4 py-2 text-sm text-emerald-900 focus-visible:outline-2 focus-visible:outline-sky-600'
        }
      >
        {announcement}
      </p>
      <PaginatedTable
        label="Console users"
        columns={columns}
        data={data}
        error={isAccessDenied(error) ? null : error}
        isFetching={isFetching}
        onRetry={() => {
          void refetch();
        }}
        getRowId={getRowId}
        pagination={pagination}
        sortFields={CONSOLE_USER_PAGINATION.sortFields}
        rowActions={rowActions}
        emptyTitle="No console users"
      />
      {dialog?.kind === 'create' && (
        <CreateConsoleUserDialog
          pending={pending}
          error={failureNode}
          onCancel={close}
          returnFocus={dialog.trigger}
          fallbackFocus={statusRef}
          onSubmit={(user, onSettled) => {
            run('create', user.username, `User ${user.username} created.`, {
              send: () => createConsoleUser(user),
              secret: user.password,
              onSettled,
            });
          }}
        />
      )}
      {dialog?.kind === 'reset_password' && (
        <ResetPasswordDialog
          username={dialog.user.username}
          self={dialog.user.username === myName}
          pending={pending}
          error={failureNode}
          onCancel={close}
          returnFocus={dialog.trigger}
          fallbackFocus={statusRef}
          onSubmit={(password, onSettled) => {
            const name = dialog.user.username;
            run('reset_password', name, `Password of ${name} reset.`, {
              send: () => resetConsoleUserPassword(name, password),
              secret: password,
              onSettled,
              signOut: selfNotice(name, 'password_changed'),
            });
          }}
        />
      )}
      {dialog?.kind === 'set_role' && (
        <ChangeRoleDialog
          username={dialog.user.username}
          self={dialog.user.username === myName}
          newRole={otherRole(dialog.user.role)}
          pending={pending}
          error={failureNode}
          onCancel={close}
          returnFocus={dialog.trigger}
          fallbackFocus={statusRef}
          onConfirm={() => {
            const name = dialog.user.username;
            const role = otherRole(dialog.user.role);
            run('set_role', name, `${name} is now ${roleLabel(role)}.`, {
              send: () => setConsoleUserRole(name, role),
              signOut: selfNotice(name, 'role_changed'),
            });
          }}
        />
      )}
      {(dialog?.kind === 'disable' || dialog?.kind === 'enable') && (
        <DisableUserDialog
          username={dialog.user.username}
          self={dialog.user.username === myName}
          action={dialog.kind}
          pending={pending}
          error={failureNode}
          onCancel={close}
          returnFocus={dialog.trigger}
          fallbackFocus={statusRef}
          onConfirm={() => {
            const name = dialog.user.username;
            const enabling = dialog.kind === 'enable';
            run(
              dialog.kind,
              name,
              `User ${name} ${enabling ? 'enabled' : 'disabled'}.`,
              {
                send: () => setConsoleUserEnabled(name, enabling),
                signOut: enabling
                  ? undefined
                  : selfNotice(name, 'account_disabled'),
              },
            );
          }}
        />
      )}
    </div>
  );
}

/**
 * Console users (`/admin/console-users`): the server-paginated list of
 * the accounts that can sign in to this console, with create, role change,
 * password reset, disable and enable.
 *
 * Admin-only (`AdminOnlyPage`): a read-only user gets the not-available
 * panel and no request is sent. Every action goes through a dialog that
 * names the target user and flags an action on one's own account; nothing
 * is shown as changed until the server has confirmed and the list has
 * been refetched, and a request cannot be sent twice. Where the list
 * shows every user, the controls that would disable or demote the only
 * active admin are disabled with an explanation - a courtesy: the server
 * enforces the rule and its refusal is shown like any other. A `429` on a
 * change is reported with its "Try again in N s"; the list is never
 * refreshed on a timer.
 *
 * Passwords are handled as described at `usePasswordFields` and
 * `useConsoleUserRequests`. Resetting one's own password, disabling one's
 * own account or changing one's own role revokes the current session: the
 * refetch that follows answers `401` and the console shows the login page
 * saying why.
 */
export function ConsoleUsersPage() {
  return (
    <AdminOnlyPage area="console user management">
      {(onDenied) => <ConsoleUsersContent onDenied={onDenied} />}
    </AdminOnlyPage>
  );
}
