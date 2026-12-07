import { screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';

import { LOGIN_ERROR_INVALID } from '../auth/LoginForm';
import { MOCK_PASSPHRASE, mockBackend } from '../test/msw/mockBackend';
import { renderApp } from '../test/renderApp';

/**
 * Login page behaviour named by spec 01.0/04 requirement 2. The wider auth
 * flow (throttling, 415, storage hygiene, logout) lives in
 * `src/auth/auth.test.tsx`; the same flow runs against the real listener in
 * `e2e/login.spec.ts`.
 */

const LOGIN = '/admin/api/v1/auth/login';

async function loginForm() {
  return {
    username: await screen.findByLabelText('Username'),
    password: screen.getByLabelText('Password'),
    submit: screen.getByRole('button', { name: 'Sign in' }),
  };
}

describe('LoginPage', () => {
  it('validates empty fields without calling the server', async () => {
    const { router } = renderApp('/admin/login', { as: 'anonymous' });
    const form = await loginForm();

    await userEvent.click(form.submit);

    expect(screen.getByText('Enter your username.')).toBeInTheDocument();
    expect(screen.getByText('Enter your password.')).toBeInTheDocument();
    expect(form.username).toBeInvalid();
    expect(form.password).toBeInvalid();
    expect(mockBackend.requestsTo('POST', LOGIN)).toHaveLength(0);
    expect(router.history.location.pathname).toBe('/admin/login');
  });

  it('treats a whitespace-only username as empty', async () => {
    renderApp('/admin/login', { as: 'anonymous' });
    const form = await loginForm();
    const user = userEvent.setup();

    await user.type(form.username, '   ');
    await user.type(form.password, MOCK_PASSPHRASE);
    await user.click(form.submit);

    expect(screen.getByText('Enter your username.')).toBeInTheDocument();
    expect(mockBackend.requestsTo('POST', LOGIN)).toHaveLength(0);
  });

  it('renders the generic error for rejected credentials and stays put', async () => {
    const { router } = renderApp('/admin/login', { as: 'anonymous' });
    const form = await loginForm();
    const user = userEvent.setup();

    await user.type(form.username, 'alice');
    await user.type(form.password, ['wrong', 'passphrase'].join('-'));
    await user.click(form.submit);

    const alert = await screen.findByRole('alert');
    expect(alert).toHaveTextContent(LOGIN_ERROR_INVALID);
    // The server's own 401 wording is never echoed.
    expect(alert).not.toHaveTextContent('invalid credentials');
    expect(form.password).toHaveValue('');
    expect(router.history.location.pathname).toBe('/admin/login');
    expect(mockBackend.session).toBeNull();
  });

  it('redirects to /admin/dashboard after a successful login', async () => {
    const { router } = renderApp('/admin/login', { as: 'anonymous' });
    const form = await loginForm();
    const user = userEvent.setup();

    await user.type(form.username, 'alice');
    await user.type(form.password, MOCK_PASSPHRASE);
    await user.click(form.submit);

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();
    await waitFor(() => {
      expect(router.history.location.pathname).toBe('/admin/dashboard');
    });
    expect(screen.getByTestId('username')).toHaveTextContent('alice');
  });
});
