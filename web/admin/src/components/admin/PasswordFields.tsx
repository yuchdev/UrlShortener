import { useCallback, useState, type RefObject } from 'react';

import {
  PASSWORD_MAX_BYTES,
  PASSWORD_MIN_BYTES,
  passwordByteLength,
  passwordProblem,
} from '../../model/consoleUser';
import { Button } from '../ui/Button';
import { Input } from '../ui/Input';

/** State of a new-password entry; see {@link usePasswordFields}. */
export interface PasswordFieldsState {
  /** The password as typed: never trimmed, never normalised. */
  password: string;
  /** The repeated entry. */
  confirmation: string;
  /** Whether the two fields show their text. Starts `false`. */
  shown: boolean;
  /** Message under the password field, if any. */
  passwordError: string | undefined;
  /** Message under the confirmation field, if any. */
  confirmationError: string | undefined;
  /** Replaces the password (an edit). */
  setPassword: (value: string) => void;
  /** Replaces the confirmation (an edit). */
  setConfirmation: (value: string) => void;
  /** Shows or hides both fields. */
  toggleShown: () => void;
  /**
   * Checks both fields and shows what is wrong.
   *
   * @returns `true` when the password is 12-1024 UTF-8 bytes long and the
   *   confirmation is identical to it.
   */
  validate: () => boolean;
  /** Forgets both entries and hides the fields again. */
  clear: () => void;
}

/**
 * Holds a new password and its confirmation for exactly as long as a form
 * needs them.
 *
 * The two strings live in this hook's component state and nowhere else:
 * not in the query cache, a mutation, the URL, a log or an error text.
 * The owner calls `clear()` the moment its request settles - success or
 * failure - and the state disappears with the form when it closes.
 * Messages state lengths and "does not match" only; they never repeat any
 * part of an entry.
 *
 * @returns The state and its transitions.
 */
export function usePasswordFields(): PasswordFieldsState {
  const [password, setPasswordValue] = useState('');
  const [confirmation, setConfirmationValue] = useState('');
  const [shown, setShown] = useState(false);
  const [passwordError, setPasswordError] = useState<string>();
  const [confirmationError, setConfirmationError] = useState<string>();

  const setPassword = useCallback((value: string) => {
    setPasswordValue(value);
    setPasswordError(undefined);
  }, []);
  const setConfirmation = useCallback((value: string) => {
    setConfirmationValue(value);
    setConfirmationError(undefined);
  }, []);
  const toggleShown = useCallback(() => {
    setShown((previous) => !previous);
  }, []);
  const clear = useCallback(() => {
    setPasswordValue('');
    setConfirmationValue('');
    setShown(false);
  }, []);

  const validate = () => {
    const problem = passwordProblem(password);
    const mismatch =
      confirmation === password
        ? undefined
        : 'The two entries are not the same.';
    setPasswordError(problem ?? undefined);
    setConfirmationError(problem === null ? mismatch : undefined);
    return problem === null && mismatch === undefined;
  };

  return {
    password,
    confirmation,
    shown,
    passwordError,
    confirmationError,
    setPassword,
    setConfirmation,
    toggleShown,
    validate,
    clear,
  };
}

/** Props of {@link PasswordFields}. */
export interface PasswordFieldsProps {
  /** From {@link usePasswordFields}. */
  state: PasswordFieldsState;
  /** The request is in flight: the fields cannot be edited. */
  pending: boolean;
  /** Label of the first field. Defaults to "Password". */
  label?: string;
  /** Ref to the first field (e.g. to focus it when a dialog opens). */
  inputRef?: RefObject<HTMLInputElement | null>;
}

/**
 * The new-password pair of the create and reset dialogs.
 *
 * Both are `type="password"` with `autocomplete="new-password"` (no
 * password manager fills in a saved credential) until the operator
 * presses "Show passwords"; hidden again by default every time. The hint
 * under the first field counts the entry in UTF-8 bytes as the server
 * does - length only: there is no strength meter and no composition rule
 * to hint at. While a request is in flight the fields are read-only
 * rather than disabled, so focus is not dropped.
 */
export function PasswordFields({
  state,
  pending,
  label = 'Password',
  inputRef,
}: PasswordFieldsProps) {
  const type = state.shown ? 'text' : 'password';
  const bytes = passwordByteLength(state.password);
  return (
    <>
      <Input
        ref={inputRef}
        label={label}
        name="new-password"
        type={type}
        autoComplete="new-password"
        autoCapitalize="none"
        autoCorrect="off"
        spellCheck={false}
        required
        readOnly={pending}
        value={state.password}
        error={state.passwordError}
        hint={
          `Length: ${String(bytes)} bytes. Allowed: ` +
          `${String(PASSWORD_MIN_BYTES)} to ${String(PASSWORD_MAX_BYTES)} ` +
          'bytes; any characters, used exactly as typed.'
        }
        onChange={(event) => {
          state.setPassword(event.target.value);
        }}
      />
      <Input
        label={`Repeat ${label.toLowerCase()}`}
        name="new-password-confirmation"
        type={type}
        autoComplete="new-password"
        autoCapitalize="none"
        autoCorrect="off"
        spellCheck={false}
        required
        readOnly={pending}
        value={state.confirmation}
        error={state.confirmationError}
        onChange={(event) => {
          state.setConfirmation(event.target.value);
        }}
      />
      <div>
        <Button
          variant="ghost"
          size="sm"
          aria-pressed={state.shown}
          onClick={state.toggleShown}
        >
          Show passwords
        </Button>
      </div>
    </>
  );
}
