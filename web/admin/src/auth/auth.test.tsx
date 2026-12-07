import { QueryClientProvider } from '@tanstack/react-query';
import { createMemoryHistory, RouterProvider } from '@tanstack/react-router';
import { act, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import { apiClient, hasCsrfToken } from '../api/apiClient';
import { AppProviders, createQueryClient } from '../app/providers';
import { createAppRouter } from '../app/router';
import { apiPath } from '../test/msw/handlers';
import {
  ADMIN_IDENTITY,
  apiErrorResponse,
  MOCK_PASSPHRASE,
  READ_ONLY_IDENTITY,
  mockBackend,
  rejectUnlessAuthorized,
  unsupportedMediaTypeResponse,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp } from '../test/renderApp';
import { AuthProvider } from './AuthProvider';
import {
  LOGIN_ERROR_INVALID,
  LOGIN_ERROR_REJECTED,
  LOGIN_ERROR_THROTTLED,
  LOGIN_ERROR_UNAVAILABLE,
} from './LoginForm';
import { PermissionGate } from './PermissionGate';

const ME = '/admin/api/v1/auth/me';
const LOGIN = '/admin/api/v1/auth/login';
const LOGOUT = '/admin/api/v1/auth/logout';

async function findLoginForm() {
  const username = await screen.findByLabelText('Username');
  return {
    username,
    password: screen.getByLabelText('Password'),
    submit: screen.getByRole('button', { name: 'Sign in' }),
  };
}

async function signIn(username: string, passphrase: string) {
  const user = userEvent.setup();
  const form = await findLoginForm();
  await user.type(form.username, username);
  await user.type(form.password, passphrase);
  await user.click(form.submit);
  return form;
}

function navLabels(): (string | null)[] {
  const nav = screen.getByRole('navigation', { name: 'Main navigation' });
  return within(nav)
    .getAllByRole('link')
    .map((link) => link.textContent);
}

describe('route guard', () => {
  it('redirects an anonymous user from /admin/dashboard to /admin/login', async () => {
    const { router } = renderApp('/admin/dashboard', { as: 'anonymous' });

    await findLoginForm();
    expect(router.history.location.pathname).toBe('/admin/login');
    expect(screen.queryByRole('banner')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('navigation', { name: 'Main navigation' }),
    ).not.toBeInTheDocument();
  });

  it('shows a loader, not the page, while the session is being checked', async () => {
    renderApp('/admin/dashboard');

    expect(await screen.findByRole('status')).toHaveTextContent(
      'Checking session',
    );
    expect(screen.queryByRole('main')).not.toBeInTheDocument();
    expect(await screen.findByRole('main')).toBeInTheDocument();
  });

  it('sends an authenticated user away from /admin/login to the dashboard', async () => {
    const { router } = renderApp('/admin/login', { as: 'admin' });

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/dashboard');
  });

  it('shows a retryable error when the session cannot be determined', async () => {
    let failing = true;
    server.use(
      http.get(apiPath('/auth/me'), () =>
        failing
          ? apiErrorResponse(500, 'internal_error', 'boom')
          : undefined,
      ),
    );
    const { router } = renderApp('/admin/dashboard');

    expect(
      await screen.findByText('Unable to verify your session'),
    ).toBeInTheDocument();
    // Neither the page nor the login form: the state is unknown.
    expect(screen.queryByRole('main')).not.toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/dashboard');

    failing = false;
    await userEvent.click(screen.getByRole('button', { name: 'Try again' }));

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();
  });
});

describe('login', () => {
  it('signs in and lands on /admin/dashboard', async () => {
    const { router } = renderApp('/admin/login', { as: 'anonymous' });

    await signIn('alice', MOCK_PASSPHRASE);

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/dashboard');
    expect(screen.getByTestId('username')).toHaveTextContent('alice');
    expect(screen.getByTestId('role-badge')).toHaveTextContent('Admin');

    const [login] = mockBackend.requestsTo('POST', LOGIN);
    expect(login?.headers.get('Content-Type')).toBe('application/json');
    // Login is CSRF-exempt: there is no session to bind a token to yet.
    expect(login?.headers.has('X-CSRF-Token')).toBe(false);
    // The login response is the identity: no second auth.me round-trip.
    expect(mockBackend.requestsTo('GET', ME)).toHaveLength(1);
    expect(hasCsrfToken()).toBe(true);
  });

  it('falls back to auth.me when the login body is not the identity', async () => {
    server.use(
      http.post(apiPath('/auth/login'), () => {
        mockBackend.signIn({
          username: 'alice',
          role: 'admin',
          permissions: ['analytics:read'],
        });
        return HttpResponse.json({});
      }),
    );
    const { router } = renderApp('/admin/login', { as: 'anonymous' });

    await signIn('alice', MOCK_PASSPHRASE);

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/dashboard');
    expect(mockBackend.requestsTo('GET', ME)).toHaveLength(2);
  });

  it('shows the same generic error for a wrong password and an unknown user', async () => {
    const { router } = renderApp('/admin/login', { as: 'anonymous' });
    const wrong = ['not', 'the', 'passphrase'].join('-');

    const form = await signIn('alice', wrong);
    const first = await screen.findByTestId('login-error');
    expect(first).toHaveTextContent(LOGIN_ERROR_INVALID);
    const wrongPasswordText = first.textContent;
    // The password field is emptied after the attempt.
    expect(form.password).toHaveValue('');

    const user = userEvent.setup();
    await user.clear(form.username);
    await user.type(form.username, 'nobody');
    await user.type(form.password, MOCK_PASSPHRASE);
    await user.click(form.submit);

    await waitFor(() => {
      expect(mockBackend.requestsTo('POST', LOGIN)).toHaveLength(2);
    });
    const second = await screen.findByTestId('login-error');
    expect(second.textContent).toBe(wrongPasswordText);
    // The server's own wording is not echoed.
    expect(second).not.toHaveTextContent('invalid credentials');
    expect(router.history.location.pathname).toBe('/admin/login');
    expect(hasCsrfToken()).toBe(false);
  });

  it('shows a throttled message on 429', async () => {
    mockBackend.setLoginThrottled(true);
    const { router } = renderApp('/admin/login', { as: 'anonymous' });

    await signIn('alice', MOCK_PASSPHRASE);

    expect(await screen.findByTestId('login-error')).toHaveTextContent(
      LOGIN_ERROR_THROTTLED,
    );
    expect(router.history.location.pathname).toBe('/admin/login');
  });

  it('shows the request-rejected message on 415', async () => {
    server.use(
      http.post(apiPath('/auth/login'), () => unsupportedMediaTypeResponse()),
    );
    const { router } = renderApp('/admin/login', { as: 'anonymous' });

    await signIn('alice', MOCK_PASSPHRASE);

    const alert = await screen.findByTestId('login-error');
    expect(alert).toHaveTextContent(LOGIN_ERROR_REJECTED);
    expect(alert).not.toHaveTextContent('Content-Type');
    expect(router.history.location.pathname).toBe('/admin/login');
  });

  it('shows a neutral message when the server is failing', async () => {
    server.use(
      http.post(apiPath('/auth/login'), () =>
        apiErrorResponse(500, 'internal_error', 'db exploded at row 7'),
      ),
    );
    renderApp('/admin/login', { as: 'anonymous' });

    await signIn('alice', MOCK_PASSPHRASE);

    const alert = await screen.findByTestId('login-error');
    expect(alert).toHaveTextContent(LOGIN_ERROR_UNAVAILABLE);
    expect(alert).not.toHaveTextContent('db exploded');
  });

  it('validates required fields without calling the server', async () => {
    renderApp('/admin/login', { as: 'anonymous' });
    const form = await findLoginForm();

    await userEvent.click(form.submit);

    expect(screen.getByText('Enter your username.')).toBeInTheDocument();
    expect(screen.getByText('Enter your password.')).toBeInTheDocument();
    expect(form.username).toBeInvalid();
    expect(mockBackend.requestsTo('POST', LOGIN)).toHaveLength(0);
  });

  it('keeps credentials out of the URL, console, cookies and web storage', async () => {
    const consoleSpies = (
      ['log', 'info', 'warn', 'error', 'debug'] as const
    ).map((level) => vi.spyOn(console, level));
    const setItem = vi.spyOn(Storage.prototype, 'setItem');
    const { router } = renderApp('/admin/login', { as: 'anonymous' });

    const form = await signIn('alice', MOCK_PASSPHRASE);
    await screen.findByRole('heading', { level: 1, name: 'Dashboard' });

    expect(form.password).not.toBeInTheDocument();
    const secrets = [MOCK_PASSPHRASE, mockBackend.csrf];
    const logged = consoleSpies
      .flatMap((spy) => spy.mock.calls)
      .map((args) => args.map(String).join(' '))
      .join('\n');
    for (const secret of secrets) {
      expect(logged).not.toContain(secret);
      expect(router.history.location.href).not.toContain(secret);
      expect(document.cookie).not.toContain(secret);
      for (const entry of mockBackend.requests) {
        expect(entry.path).not.toContain(secret);
      }
    }
    expect(setItem).not.toHaveBeenCalled();
    expect(document.cookie).toBe('');
  });
});

describe('session lifetime', () => {
  it('drops the session and returns to /admin/login on a 401 mid-session', async () => {
    server.use(
      http.get(apiPath('/url-pairs'), ({ request }) => {
        mockBackend.record(request);
        return (
          rejectUnlessAuthorized(request) ?? HttpResponse.json({ items: [] })
        );
      }),
    );
    const { router } = renderApp('/admin/url-pairs');
    await screen.findByRole('heading', { level: 1, name: 'URL Pairs' });
    await expect(apiClient.get('/url-pairs')).resolves.toEqual({ items: [] });

    mockBackend.expireSession();
    await act(async () => {
      await expect(apiClient.get('/url-pairs')).rejects.toMatchObject({
        status: 401,
        code: 'not_authenticated',
      });
    });

    await findLoginForm();
    expect(router.history.location.pathname).toBe('/admin/login');
    expect(screen.queryByRole('banner')).not.toBeInTheDocument();
    expect(hasCsrfToken()).toBe(false);
  });

  it('logs out with the CSRF header and returns to /admin/login', async () => {
    const { router } = renderApp('/admin/dashboard');
    await screen.findByRole('heading', { level: 1, name: 'Dashboard' });
    const expectedCsrf = mockBackend.csrf;

    await userEvent.click(screen.getByRole('button', { name: 'Log out' }));

    await findLoginForm();
    expect(router.history.location.pathname).toBe('/admin/login');
    const [logout] = mockBackend.requestsTo('POST', LOGOUT);
    expect(logout?.headers.get('X-CSRF-Token')).toBe(expectedCsrf);
    expect(logout?.headers.get('Content-Type')).toBe('application/json');
    expect(mockBackend.session).toBeNull();
    expect(hasCsrfToken()).toBe(false);

    // The guard still holds after logout.
    await act(async () => {
      await router.navigate({ to: '/dashboard' });
    });
    await findLoginForm();
    expect(router.history.location.pathname).toBe('/admin/login');
  });

  it('clears cached server data on logout', async () => {
    const queryClient = createQueryClient();
    mockBackend.signIn(ADMIN_IDENTITY);
    const router = createAppRouter(
      createMemoryHistory({ initialEntries: ['/admin/dashboard'] }),
    );
    render(
      <AppProviders queryClient={queryClient}>
        <RouterProvider router={router} />
      </AppProviders>,
    );
    await screen.findByRole('heading', { level: 1, name: 'Dashboard' });
    queryClient.setQueryData(['url-pairs', 'list'], { items: ['cached'] });

    await userEvent.click(screen.getByRole('button', { name: 'Log out' }));
    await findLoginForm();

    expect(queryClient.getQueryData(['url-pairs', 'list'])).toBeUndefined();
    expect(queryClient.getQueryData(['auth', 'me'])).toBeNull();
  });

  it('stays signed in and says so when logout is not confirmed', async () => {
    server.use(
      http.post(apiPath('/auth/logout'), () =>
        apiErrorResponse(500, 'internal_error', 'boom'),
      ),
    );
    const { router } = renderApp('/admin/dashboard');
    await screen.findByRole('heading', { level: 1, name: 'Dashboard' });

    await userEvent.click(screen.getByRole('button', { name: 'Log out' }));

    expect(await screen.findByRole('alert')).toHaveTextContent(
      'Sign-out could not be confirmed',
    );
    expect(router.history.location.pathname).toBe('/admin/dashboard');
    expect(screen.getByTestId('username')).toHaveTextContent('alice');
  });
});

describe('role-aware UI hints', () => {
  it('shows Console Users to an admin', async () => {
    renderApp('/admin/dashboard', { as: 'admin' });
    await screen.findByRole('main');

    expect(navLabels()).toContain('Console Users');
    expect(navLabels()).toHaveLength(11);
    expect(screen.getByTestId('role-badge')).toHaveTextContent('Admin');
  });

  it('hides Console Users from a read-only user', async () => {
    renderApp('/admin/dashboard', { as: 'read-only' });
    await screen.findByRole('main');

    expect(navLabels()).not.toContain('Console Users');
    // Admin-only as well since Task 07.0.
    expect(navLabels()).not.toContain('Audit Log');
    // The identity explorer is Admin-only since Task 05.0.
    expect(navLabels()).toEqual([
      'Dashboard',
      'Analytics Overview',
      'URL Pairs',
      'Referrers',
      'Exports',
      'Settings',
    ]);
    expect(screen.getByTestId('username')).toHaveTextContent('bob');
    expect(screen.getByTestId('role-badge')).toHaveTextContent('Read-only');
  });

  it('shows a not-available panel on /admin/console-users for read-only', async () => {
    renderApp('/admin/console-users', { as: 'read-only' });

    const main = await screen.findByRole('main');
    expect(within(main).getByText('Not available')).toBeInTheDocument();
    expect(
      within(main).queryByRole('heading', { name: 'Console Users' }),
    ).not.toBeInTheDocument();
  });
});

describe('PermissionGate', () => {
  function renderGate(as: 'admin' | 'read-only') {
    mockBackend.signIn(as === 'admin' ? ADMIN_IDENTITY : READ_ONLY_IDENTITY);
    render(
      <QueryClientProvider client={createQueryClient()}>
        <AuthProvider>
          <PermissionGate permission="url_pairs:write" fallback={<p>hidden</p>}>
            <button type="button">Disable link</button>
          </PermissionGate>
          <PermissionGate permission="url_pairs:read">
            <p>list</p>
          </PermissionGate>
        </AuthProvider>
      </QueryClientProvider>,
    );
  }

  it('renders children when the permission is held', async () => {
    renderGate('admin');

    expect(
      await screen.findByRole('button', { name: 'Disable link' }),
    ).toBeInTheDocument();
    expect(screen.queryByText('hidden')).not.toBeInTheDocument();
  });

  it('renders the fallback when it is not', async () => {
    renderGate('read-only');

    expect(await screen.findByText('list')).toBeInTheDocument();
    expect(screen.getByText('hidden')).toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: 'Disable link' }),
    ).not.toBeInTheDocument();
  });
});
