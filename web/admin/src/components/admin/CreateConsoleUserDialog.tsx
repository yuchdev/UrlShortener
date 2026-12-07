import {
  useId,
  useRef,
  useState,
  type KeyboardEvent,
  type ReactNode,
  type RefObject,
} from 'react';

import type { NewConsoleUser } from '../../api/consoleUsersApi';
import { roleLabel } from '../../model/auth';
import {
  CONSOLE_USER_ROLES,
  DEFAULT_NEW_USER_ROLE,
  USERNAME_RULES,
  usernameProblem,
  type ConsoleUserRole,
} from '../../model/consoleUser';
import { parseEnumParam } from '../../model/searchParams';
import { ConfirmDialog } from '../ui/ConfirmDialog';
import { Input } from '../ui/Input';
import { PasswordFields, usePasswordFields } from './PasswordFields';

/** Props of {@link CreateConsoleUserDialog}. */
export interface CreateConsoleUserDialogProps {
  /** The request is in flight. */
  pending: boolean;
  /** Failure of the last attempt, already rendered. */
  error?: ReactNode;
  /**
   * Sends the request.
   *
   * @param user Username, password (exactly as typed) and role.
   * @param onSettled Call it the moment the server has answered, whatever
   *   the answer: the dialog then forgets the password.
   */
  onSubmit: (user: NewConsoleUser, onSettled: () => void) => void;
  /** Closes without sending anything. */
  onCancel: () => void;
  /** The control that opened the dialog. */
  returnFocus: HTMLElement | null;
  /** Focus target should that control be gone. */
  fallbackFocus?: RefObject<HTMLElement | null>;
}

const SELECT_CLASS =
  'rounded-md border border-slate-300 bg-white px-3 py-2 text-sm ' +
  'text-slate-900 focus-visible:outline-2 focus-visible:outline-offset-1 ' +
  'focus-visible:outline-sky-600';

/**
 * Creates a console user (`POST /console-users` with exactly `{username,
 * password, role}`).
 *
 * The username is checked against the one canonical grammar before
 * anything is sent, with a message that says what is allowed. The role is
 * one of exactly two and starts at read-only: an admin is created only by
 * choosing so. The password is typed twice and handled as described at
 * `usePasswordFields`; after a refusal the username and role stay, the
 * password does not. On success the page closes the dialog, so the next
 * one opens empty.
 */
export function CreateConsoleUserDialog({
  pending,
  error,
  onSubmit,
  onCancel,
  returnFocus,
  fallbackFocus,
}: CreateConsoleUserDialogProps) {
  const [username, setUsername] = useState('');
  const [usernameError, setUsernameError] = useState<string>();
  const [role, setRole] = useState<ConsoleUserRole>(DEFAULT_NEW_USER_ROLE);
  const fields = usePasswordFields();
  const firstField = useRef<HTMLInputElement>(null);
  const roleId = useId();
  const roleHintId = useId();

  const submit = () => {
    if (pending) {
      return;
    }
    const problem = usernameProblem(username);
    setUsernameError(problem ?? undefined);
    // Both checks run, so every problem is shown at once.
    const passwordOk = fields.validate();
    if (problem !== null || !passwordOk) {
      return;
    }
    onSubmit({ username, password: fields.password, role }, fields.clear);
  };

  const handleKeyDown = (event: KeyboardEvent<HTMLDivElement>) => {
    if (event.key === 'Enter' && event.target instanceof HTMLInputElement) {
      event.preventDefault();
      submit();
    }
  };

  return (
    <ConfirmDialog
      title="Create console user"
      confirmLabel="Create user"
      pendingLabel="Creating…"
      confirmVariant="primary"
      pending={pending}
      error={error}
      onConfirm={submit}
      onCancel={onCancel}
      returnFocus={returnFocus}
      fallbackFocus={fallbackFocus}
      initialFocus={firstField}
      extra={
        <div className="flex flex-col gap-3" onKeyDown={handleKeyDown}>
          <Input
            ref={firstField}
            label="Username"
            name="console-username"
            type="text"
            autoComplete="off"
            autoCapitalize="none"
            autoCorrect="off"
            spellCheck={false}
            required
            readOnly={pending}
            value={username}
            error={usernameError}
            hint={USERNAME_RULES}
            onChange={(event) => {
              setUsername(event.target.value);
              setUsernameError(undefined);
            }}
          />
          <div className="flex flex-col gap-1">
            <label
              htmlFor={roleId}
              className="text-sm font-medium text-slate-700"
            >
              Role
            </label>
            <select
              id={roleId}
              className={SELECT_CLASS}
              aria-describedby={roleHintId}
              value={role}
              onChange={(event) => {
                if (pending) {
                  return;
                }
                const next = parseEnumParam(
                  event.target.value,
                  CONSOLE_USER_ROLES,
                );
                if (next !== undefined) {
                  setRole(next);
                }
              }}
            >
              {CONSOLE_USER_ROLES.map((value) => (
                <option key={value} value={value}>
                  {roleLabel(value)}
                </option>
              ))}
            </select>
            <p id={roleHintId} className="text-xs text-slate-500">
              Read-only can view; Admin can also change links, manage console
              users and read the audit log.
            </p>
          </div>
          <PasswordFields state={fields} pending={pending} />
        </div>
      }
    >
      <p>
        The new user can sign in at once. Pass the password on yourself: the
        console does not send or show it again. A username cannot be changed
        or reused later.
      </p>
    </ConfirmDialog>
  );
}
