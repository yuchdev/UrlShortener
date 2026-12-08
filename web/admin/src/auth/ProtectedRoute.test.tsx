import { screen } from '@testing-library/react';
import { delay, http } from 'msw';
import { describe, expect, it } from 'vitest';

import { apiPath } from '../test/msw/handlers';
import { mockBackend } from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp } from '../test/renderApp';

/**
 * The three auth states of the route guard named by spec 01.0/04
 * requirement 3 (`checking`, `anonymous`, `authenticated`). The `error`
 * state and the mid-session 401 are covered in `auth.test.tsx`.
 */
describe('ProtectedRoute', () => {
  it('checking: shows the session loader and neither the page nor the login form', async () => {
    // Hold auth.me open so the guard stays in `checking`.
    server.use(
      http.get(apiPath('/auth/me'), async () => {
        await delay('infinite');
        return undefined;
      }),
    );
    const { router } = renderApp('/admin/dashboard');

    expect(await screen.findByRole('status')).toHaveTextContent(
      'Checking session',
    );
    expect(screen.queryByRole('main')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Username')).not.toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/dashboard');
  });

  it('anonymous: redirects to /admin/login without rendering the shell', async () => {
    const { router } = renderApp('/admin/dashboard', { as: 'anonymous' });

    expect(await screen.findByLabelText('Username')).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/login');
    expect(screen.queryByRole('banner')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('navigation', { name: 'Main navigation' }),
    ).not.toBeInTheDocument();
    expect(
      screen.queryByRole('heading', { level: 1, name: 'Dashboard' }),
    ).not.toBeInTheDocument();
    expect(mockBackend.requestsTo('GET', '/admin/api/v1/auth/me')).toHaveLength(
      1,
    );
  });

  it('authenticated: renders the protected page inside the shell', async () => {
    const { router } = renderApp('/admin/dashboard', { as: 'admin' });

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();
    expect(screen.getByRole('banner')).toBeInTheDocument();
    expect(
      screen.getByRole('navigation', { name: 'Main navigation' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/dashboard');
  });
});
