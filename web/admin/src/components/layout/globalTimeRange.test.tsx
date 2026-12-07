import { screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';

import { renderApp } from '../../test/renderApp';

async function selectors() {
  return {
    timeRange: await screen.findByRole('combobox', { name: 'Time range' }),
    timezone: await screen.findByRole('combobox', { name: 'Timezone' }),
  };
}

describe('global time range in the URL', () => {
  it('shows the defaults and leaves the URL clean', async () => {
    const { router } = renderApp('/admin/dashboard');
    const { timeRange, timezone } = await selectors();
    expect(timeRange).toHaveValue('24h');
    expect(timezone).toHaveValue('local');
    expect(router.history.location.search).toBe('');
  });

  it('restores the selection from a shared link', async () => {
    renderApp('/admin/dashboard?range=30d&tz=utc');
    const { timeRange, timezone } = await selectors();
    expect(timeRange).toHaveValue('30d');
    expect(timezone).toHaveValue('utc');
  });

  it('shows defaults for a tampered link', async () => {
    renderApp('/admin/dashboard?range=forever&tz=%3Cscript%3E&bucket=minute');
    const { timeRange, timezone } = await selectors();
    expect(timeRange).toHaveValue('24h');
    expect(timezone).toHaveValue('local');
  });

  it('shows a custom calendar range as such', async () => {
    renderApp('/admin/dashboard?range=custom&from=2026-11-01&to=2026-11-30');
    const { timeRange } = await selectors();
    expect(timeRange).toHaveValue('custom');
  });

  it('writes the selection to the URL and carries it across pages', async () => {
    const { router } = renderApp('/admin/dashboard');
    const { timeRange, timezone } = await selectors();

    await userEvent.selectOptions(timeRange, '7d');
    await userEvent.selectOptions(timezone, 'utc');
    await waitFor(() => {
      expect(router.history.location.search).toBe('?range=7d&tz=utc');
    });
    expect(timeRange).toHaveValue('7d');

    await userEvent.click(screen.getByRole('link', { name: 'URL Pairs' }));
    expect(
      await screen.findByRole('heading', { level: 1, name: 'URL Pairs' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/url-pairs');
    expect(router.history.location.search).toBe('?range=7d&tz=utc');
    expect(
      screen.getByRole('combobox', { name: 'Time range' }),
    ).toHaveValue('7d');
  });

  it('does not carry page-local params across pages', async () => {
    const { router } = renderApp('/admin/dashboard?range=7d&page=4&q=abc');
    await selectors();
    await userEvent.click(screen.getByRole('link', { name: 'URL Pairs' }));
    await screen.findByRole('heading', { level: 1, name: 'URL Pairs' });
    expect(router.history.location.search).toBe('?range=7d');
  });

  it('drops a param again when the default is re-selected', async () => {
    const { router } = renderApp('/admin/dashboard?range=7d&tz=utc');
    const { timeRange, timezone } = await selectors();

    await userEvent.selectOptions(timeRange, '24h');
    await waitFor(() => {
      expect(router.history.location.search).toBe('?tz=utc');
    });
    await userEvent.selectOptions(timezone, 'local');
    await waitFor(() => {
      expect(router.history.location.search).toBe('');
    });
    expect(timeRange).toHaveValue('24h');
  });

  it('does not leak the selection onto the login page after logout', async () => {
    const { router } = renderApp('/admin/dashboard?range=7d');
    await selectors();
    await userEvent.click(screen.getByRole('button', { name: 'Log out' }));
    await screen.findByLabelText('Username');
    expect(router.history.location.pathname).toBe('/admin/login');
  });
});
