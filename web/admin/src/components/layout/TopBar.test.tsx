import { render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import { TopBar } from './TopBar';

describe('TopBar', () => {
  it('renders every required element with placeholders', () => {
    render(<TopBar />);

    const timeRange = screen.getByRole('combobox', { name: 'Time range' });
    expect(within(timeRange).getAllByRole('option').length).toBeGreaterThan(1);

    const timezone = screen.getByRole('combobox', { name: 'Timezone' });
    expect(
      within(timezone)
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toEqual(['Local', 'UTC']);

    expect(screen.getByTestId('environment-label')).toHaveTextContent('Local');
    expect(screen.getByTestId('username')).toBeInTheDocument();
    expect(screen.getByTestId('role-badge')).toBeInTheDocument();

    const logout = screen.getByRole('button', { name: 'Log out' });
    expect(logout).toHaveAttribute('type', 'button');
    // No handler supplied: nothing to invoke.
    expect(logout).toBeDisabled();
  });

  it('shows supplied identity values and invokes the logout handler', async () => {
    const onLogout = vi.fn();
    render(
      <TopBar
        environment="Staging"
        username="alice"
        role="Admin"
        onLogout={onLogout}
      />,
    );

    expect(screen.getByTestId('environment-label')).toHaveTextContent(
      'Staging',
    );
    expect(screen.getByTestId('username')).toHaveTextContent('alice');
    expect(screen.getByTestId('role-badge')).toHaveTextContent('Admin');

    await userEvent.click(screen.getByRole('button', { name: 'Log out' }));
    expect(onLogout).toHaveBeenCalledTimes(1);
  });

  it('is controlled by its props and reports the picked values', async () => {
    const onTimeRangeChange = vi.fn();
    const onTimezoneChange = vi.fn();
    const { rerender } = render(
      <TopBar
        timeRange="30d"
        onTimeRangeChange={onTimeRangeChange}
        timezone="utc"
        onTimezoneChange={onTimezoneChange}
      />,
    );
    const timeRange = screen.getByRole('combobox', { name: 'Time range' });
    const timezone = screen.getByRole('combobox', { name: 'Timezone' });
    expect(timeRange).toHaveValue('30d');
    expect(timezone).toHaveValue('utc');
    expect(
      within(timeRange).queryByRole('option', { name: 'Custom range' }),
    ).not.toBeInTheDocument();

    await userEvent.selectOptions(timeRange, '7d');
    await userEvent.selectOptions(timezone, 'local');
    expect(onTimeRangeChange).toHaveBeenCalledWith('7d');
    expect(onTimezoneChange).toHaveBeenCalledWith('local');
    // Controlled: the value follows the props, not the click.
    expect(timeRange).toHaveValue('30d');

    rerender(<TopBar timeRange="custom" timezone="local" />);
    expect(timeRange).toHaveValue('custom');
    expect(
      within(timeRange).getByRole('option', { name: 'Custom range' }),
    ).toBeInTheDocument();
  });

  it('lets the operator change time range and timezone', async () => {
    render(<TopBar />);

    const timeRange = screen.getByRole('combobox', { name: 'Time range' });
    await userEvent.selectOptions(timeRange, '7d');
    expect(timeRange).toHaveValue('7d');

    const timezone = screen.getByRole('combobox', { name: 'Timezone' });
    await userEvent.selectOptions(timezone, 'utc');
    expect(timezone).toHaveValue('utc');
  });
});
