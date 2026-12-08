import { screen, within } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { renderApp } from '../../test/renderApp';

describe('AdminLayout', () => {
  it('renders Sidebar and TopBar around the routed page outlet', async () => {
    renderApp('/admin/dashboard');

    const main = await screen.findByRole('main');
    expect(
      within(main).getByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();

    // Sidebar
    const nav = screen.getByRole('navigation', { name: 'Main navigation' });
    expect(nav).toBeInTheDocument();
    // TopBar
    const banner = screen.getByRole('banner');
    expect(
      within(banner).getByRole('button', { name: 'Log out' }),
    ).toBeInTheDocument();

    // The page is inside <main>, the chrome is outside it.
    expect(main).not.toContainElement(banner);
    expect(main).not.toContainElement(nav);
  });

  it('swaps the outlet content per route and keeps the chrome', async () => {
    renderApp('/admin/settings');

    const main = await screen.findByRole('main');
    expect(
      within(main).getByRole('heading', { level: 1, name: 'Settings' }),
    ).toBeInTheDocument();
    expect(screen.getByRole('banner')).toBeInTheDocument();
    expect(
      screen.getByRole('navigation', { name: 'Main navigation' }),
    ).toBeInTheDocument();
  });

  it('redirects /admin to the default dashboard route', async () => {
    const { router } = renderApp('/admin');

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/dashboard');
  });

  it('renders /admin/login outside the layout chrome', async () => {
    renderApp('/admin/login', { as: 'anonymous' });

    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    expect(screen.queryByRole('banner')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('navigation', { name: 'Main navigation' }),
    ).not.toBeInTheDocument();
  });

  it('renders a not-found state for an unknown route', async () => {
    renderApp('/admin/no-such-page');

    expect(await screen.findByText('Page not found')).toBeInTheDocument();
  });
});
