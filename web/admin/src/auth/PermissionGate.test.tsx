import { QueryClientProvider } from '@tanstack/react-query';
import { render, screen, within } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { createQueryClient } from '../app/providers';
import {
  ADMIN_IDENTITY,
  mockBackend,
  READ_ONLY_IDENTITY,
  type MockIdentity,
} from '../test/msw/mockBackend';
import { renderApp } from '../test/renderApp';
import { AuthProvider } from './AuthProvider';
import { PermissionGate } from './PermissionGate';

/**
 * Hidden-vs-visible rendering of role-derived permissions named by spec
 * 01.0/04 requirement 4.
 *
 * This is where the `read-only` role is covered: the backend cannot seed a
 * read-only account until user management lands (Task 07.0), so the e2e
 * suite exercises the `admin` role only. The identities below carry exactly
 * the `permissions[]` the real listener derives per role (ADR 0004 §5).
 */

function renderGates(identity: MockIdentity) {
  mockBackend.signIn(identity);
  render(
    <QueryClientProvider client={createQueryClient()}>
      <AuthProvider>
        <PermissionGate permission="analytics:read">
          <p>overview</p>
        </PermissionGate>
        <PermissionGate
          permission="console_users:manage"
          fallback={<p>no user management</p>}
        >
          <button type="button">Create console user</button>
        </PermissionGate>
      </AuthProvider>
    </QueryClientProvider>,
  );
}

function navLabels(): (string | null)[] {
  const nav = screen.getByRole('navigation', { name: 'Main navigation' });
  return within(nav)
    .getAllByRole('link')
    .map((link) => link.textContent);
}

describe('PermissionGate', () => {
  it('shows a control whose permission the user holds', async () => {
    renderGates(ADMIN_IDENTITY);

    expect(
      await screen.findByRole('button', { name: 'Create console user' }),
    ).toBeInTheDocument();
    expect(screen.getByText('overview')).toBeInTheDocument();
    expect(screen.queryByText('no user management')).not.toBeInTheDocument();
  });

  it('hides a control whose permission the user lacks and shows the fallback', async () => {
    renderGates(READ_ONLY_IDENTITY);

    // A permission the read-only role does hold still renders.
    expect(await screen.findByText('overview')).toBeInTheDocument();
    expect(screen.getByText('no user management')).toBeInTheDocument();
    expect(
      screen.queryByRole('button', { name: 'Create console user' }),
    ).not.toBeInTheDocument();
  });

  it('renders nothing for an anonymous visitor', async () => {
    render(
      <QueryClientProvider client={createQueryClient()}>
        <AuthProvider>
          <PermissionGate permission="analytics:read">
            <p>overview</p>
          </PermissionGate>
          <p>settled</p>
        </AuthProvider>
      </QueryClientProvider>,
    );

    expect(await screen.findByText('settled')).toBeInTheDocument();
    expect(screen.queryByText('overview')).not.toBeInTheDocument();
  });
});

describe('role-derived navigation', () => {
  it('a read-only user sees the dashboard shell but not Console Users', async () => {
    renderApp('/admin/dashboard', { as: 'read-only' });

    expect(
      await screen.findByRole('heading', { level: 1, name: 'Dashboard' }),
    ).toBeInTheDocument();
    expect(screen.getByTestId('role-badge')).toHaveTextContent('Read-only');
    expect(navLabels()).not.toContain('Console Users');
    // Admin-only since Task 07.0 (`audit.list` requires `manage_users`).
    expect(navLabels()).not.toContain('Audit Log');
    expect(navLabels()).toContain('Settings');
  });

  it('an admin sees Console Users', async () => {
    renderApp('/admin/dashboard', { as: 'admin' });

    await screen.findByRole('heading', { level: 1, name: 'Dashboard' });
    expect(screen.getByTestId('role-badge')).toHaveTextContent('Admin');
    expect(navLabels()).toContain('Console Users');
  });
});
