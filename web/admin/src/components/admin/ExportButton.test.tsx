import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it } from 'vitest';

import { captureDownloads, type DownloadCapture } from '../../test/downloads';
import { mockExports } from '../../test/msw/exports';
import {
  ADMIN_IDENTITY,
  mockBackend,
  READ_ONLY_IDENTITY,
} from '../../test/msw/mockBackend';
import { renderApp, type RenderAppOptions } from '../../test/renderApp';
import { renderInRouter } from '../../test/renderInRouter';
import { ExportButton } from './ExportButton';

let downloads: DownloadCapture;

beforeEach(() => {
  downloads = captureDownloads();
});

afterEach(() => {
  downloads.restore();
});

function exportRequests() {
  return mockBackend.requests.filter((entry) =>
    entry.path.includes('/exports'),
  );
}

async function openFrom(
  path: string,
  button: string,
  options: RenderAppOptions = {},
) {
  const user = userEvent.setup();
  renderApp(path, options);
  const opener = await screen.findByRole('button', { name: button });
  await user.click(opener);
  const dialog = await screen.findByRole('dialog', { name: 'Export data' });
  return { user, opener, dialog };
}

function RawOnly() {
  return <ExportButton kinds={['redirect-events']} label="Export events…" />;
}

function Aggregate() {
  return <ExportButton kinds={['analytics', 'redirect-events']} />;
}

describe('ExportButton', () => {
  it('renders nothing for a read-only user where only raw events are exported', async () => {
    const view = await renderInRouter(RawOnly, { as: READ_ONLY_IDENTITY });
    // The session is known once the route has rendered with a user.
    await waitFor(() => {
      expect(mockBackend.requestsTo('GET', '/admin/api/v1/auth/me')).not.toEqual(
        [],
      );
    });

    expect(view.queryByRole('button')).not.toBeInTheDocument();
    expect(view.getByTestId('route-root')).toBeEmptyDOMElement();
    expect(exportRequests()).toEqual([]);
  });

  it('renders the control for an Admin where only raw events are exported', async () => {
    const view = await renderInRouter(RawOnly, { as: ADMIN_IDENTITY });

    expect(
      await view.findByRole('button', { name: 'Export events…' }),
    ).toHaveAttribute('aria-haspopup', 'dialog');
  });

  it('offers a read-only user the aggregate type only', async () => {
    const user = userEvent.setup();
    const view = await renderInRouter(Aggregate, { as: READ_ONLY_IDENTITY });
    await user.click(await view.findByRole('button', { name: 'Export…' }));
    const dialog = await view.findByRole('dialog', { name: 'Export data' });

    // One type: no chooser at all, and no trace of the raw one.
    expect(within(dialog).queryByLabelText('What to export')).not.toBeInTheDocument();
    expect(dialog).toHaveTextContent('Analytics (aggregate counts).');
    expect(dialog).not.toHaveTextContent(/Redirect events/);
    expect(exportRequests()).toEqual([]);
  });

  it('opens without sending anything and gives focus back on Cancel', async () => {
    const { user, opener, dialog } = await openFrom(
      '/admin/dashboard',
      'Export analytics…',
    );

    expect(exportRequests()).toEqual([]);
    await user.click(within(dialog).getByRole('button', { name: 'Cancel' }));

    await waitFor(() => {
      expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    });
    expect(opener).toHaveFocus();
    expect(exportRequests()).toEqual([]);
  });

  it('is mounted on the dashboard and the analytics overview for both roles', async () => {
    for (const [path, as] of [
      ['/admin/dashboard', 'admin'],
      ['/admin/dashboard', 'read-only'],
      ['/admin/analytics/overview', 'read-only'],
    ] as const) {
      const view = renderApp(path, { as });
      expect(
        await screen.findByRole('button', { name: 'Export analytics…' }),
      ).toBeInTheDocument();
      view.unmount();
      mockBackend.reset();
    }
  });

  it('exports analytics for the range and bucket of the page', async () => {
    const { user, dialog } = await openFrom(
      '/admin/dashboard?range=7d&bucket=day',
      'Export analytics…',
    );

    expect(within(dialog).getByTestId('export-scope')).toHaveTextContent(
      'Date range: Last 7 days, one row per day',
    );
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export finished/);

    const body = mockExports.submissions[0]?.body as Record<string, unknown>;
    expect(body.bucket).toBe('day');
    expect(Number(body.to) - Number(body.from)).toBe(7 * 86_400);
    expect(downloads.count()).toBe(1);
  });

  it('exports the URL pairs the list currently filters', async () => {
    const { user, dialog } = await openFrom(
      '/admin/url-pairs?status=disabled&tag=promo&q=alpha',
      'Export URL pairs…',
    );

    const scope = within(dialog).getByTestId('export-scope');
    expect(scope).toHaveTextContent('status: disabled');
    expect(scope).toHaveTextContent('search: alpha');
    expect(scope).toHaveTextContent('tag: promo');

    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export finished/);

    expect(mockBackend.requestsTo('POST', '/admin/api/v1/exports/url-pairs')).toHaveLength(1);
    // The list's filters under the command's names; no time range.
    expect(mockExports.submissions[0]?.body).toEqual({
      format: 'csv',
      status: 'disabled',
      q: 'alpha',
      tag: 'promo',
    });
  });

  it('exports one link from its detail page, raw events for an Admin only', async () => {
    const { user, dialog } = await openFrom(
      '/admin/url-pairs/e2e-01',
      'Export this link…',
    );

    expect(within(dialog).getByTestId('export-scope')).toHaveTextContent(
      'Link: e2e-01',
    );
    // The link is fixed: there is no field to type another one.
    expect(within(dialog).queryByLabelText('Link (optional)')).not.toBeInTheDocument();
    await user.selectOptions(
      within(dialog).getByLabelText('What to export'),
      'redirect-events',
    );
    await user.click(within(dialog).getByRole('button', { name: 'Start export' }));
    await within(dialog).findByText(/Export finished/);

    const body = mockExports.submissions[0]?.body as Record<string, unknown>;
    expect(mockExports.submissions[0]?.kind).toBe('redirect-events');
    expect(body.slug).toBe('e2e-01');
  });

  it('gives a read-only user no raw-event choice on a link page', async () => {
    const { dialog } = await openFrom(
      '/admin/url-pairs/e2e-01',
      'Export this link…',
      { as: 'read-only' },
    );

    expect(within(dialog).queryByLabelText('What to export')).not.toBeInTheDocument();
    expect(dialog).not.toHaveTextContent(/Redirect events/);
    expect(
      mockBackend.requestsTo('POST', '/admin/api/v1/exports/redirect-events'),
    ).toEqual([]);
  });
});
