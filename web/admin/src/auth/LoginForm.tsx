import { useState, type FormEvent } from 'react';

import { isApiError } from '../api/apiClient';
import { Button } from '../components/ui/Button';
import { Input } from '../components/ui/Input';
import { useAuth } from './useAuth';

/**
 * Shown for every rejected credential. Deliberately identical for an unknown
 * user, an inactive user and a wrong password (ADR 0004 §2).
 */
export const LOGIN_ERROR_INVALID = 'Invalid username or password.';

/** Shown when the server throttles login attempts (`429`). */
export const LOGIN_ERROR_THROTTLED =
  'Too many sign-in attempts. Please wait a moment and try again.';

/**
 * Shown when the server refuses the request itself: `415
 * unsupported_media_type` (the listener's answer to a non-JSON content
 * type) or a `400 invalid_request`. A malformed or over-long credential is
 * not in this class - the real listener answers those with the generic 401.
 */
export const LOGIN_ERROR_REJECTED =
  'The sign-in request was not accepted. Check both fields and try again.';

/** Shown for anything else (network, 5xx). */
export const LOGIN_ERROR_UNAVAILABLE =
  'Sign-in is unavailable right now. Please try again later.';

/**
 * Maps a failed login to a fixed message. Server-provided text is never
 * rendered here, so nothing can hint at which credential was wrong.
 */
function loginErrorMessage(error: unknown): string {
  if (isApiError(error)) {
    if (error.status === 401) {
      return LOGIN_ERROR_INVALID;
    }
    if (error.status === 429) {
      return LOGIN_ERROR_THROTTLED;
    }
    if (error.status === 400 || error.status === 415) {
      return LOGIN_ERROR_REJECTED;
    }
  }
  return LOGIN_ERROR_UNAVAILABLE;
}

interface FieldErrors {
  username?: string;
  password?: string;
}

/**
 * Username/password form. On success the session state becomes
 * `authenticated` and the login page redirects; this component only reports
 * failures. The password is dropped from component state as soon as it has
 * been handed to the request, whatever the outcome.
 */
export function LoginForm() {
  const { login } = useAuth();
  const [username, setUsername] = useState('');
  const [password, setPassword] = useState('');
  const [fieldErrors, setFieldErrors] = useState<FieldErrors>({});
  const [formError, setFormError] = useState<string | null>(null);
  const [submitting, setSubmitting] = useState(false);

  const handleSubmit = (event: FormEvent<HTMLFormElement>) => {
    event.preventDefault();
    if (submitting) {
      return;
    }

    const trimmedUsername = username.trim();
    const errors: FieldErrors = {};
    if (trimmedUsername === '') {
      errors.username = 'Enter your username.';
    }
    if (password === '') {
      errors.password = 'Enter your password.';
    }
    setFieldErrors(errors);
    setFormError(null);
    if (errors.username !== undefined || errors.password !== undefined) {
      return;
    }

    const submitted = { username: trimmedUsername, password };
    setPassword('');
    setSubmitting(true);
    login(submitted)
      .catch((error: unknown) => {
        setFormError(loginErrorMessage(error));
      })
      .finally(() => {
        setSubmitting(false);
      });
  };

  return (
    // method="post" so that a submit without JavaScript could never place
    // the credentials in the URL.
    <form
      method="post"
      noValidate
      onSubmit={handleSubmit}
      className="flex flex-col gap-4"
    >
      {formError !== null && (
        <p
          role="alert"
          data-testid="login-error"
          className="rounded-md border border-red-200 bg-red-50 px-3 py-2 text-sm text-red-800"
        >
          {formError}
        </p>
      )}
      <Input
        label="Username"
        name="username"
        type="text"
        autoComplete="username"
        autoCapitalize="none"
        spellCheck={false}
        required
        value={username}
        error={fieldErrors.username}
        disabled={submitting}
        onChange={(event) => setUsername(event.target.value)}
      />
      <Input
        label="Password"
        name="password"
        type="password"
        autoComplete="current-password"
        required
        value={password}
        error={fieldErrors.password}
        disabled={submitting}
        onChange={(event) => setPassword(event.target.value)}
      />
      <Button type="submit" disabled={submitting}>
        {submitting ? 'Signing in…' : 'Sign in'}
      </Button>
    </form>
  );
}
