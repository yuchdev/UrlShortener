import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it } from 'vitest';

import { createQueryClient } from '../app/providers';
import { DIGEST_RUN, reachableStrings } from '../test/leakScan';
import {
  DEFAULT_MOCK_SETTINGS,
  mockSettings,
} from '../test/msw/exports';
import { apiPath } from '../test/msw/handlers';
import {
  MOCK_RETRY_AFTER_SECONDS,
  mockBackend,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp, type RenderAppOptions } from '../test/renderApp';

const SETTINGS = '/admin/api/v1/settings';

async function openPage(options: RenderAppOptions = {}) {
  const view = renderApp('/admin/settings', options);
  await screen.findByTestId('setting-masking');
  return view;
}

function setting(field: string): HTMLElement {
  return screen.getByTestId(`setting-${field}`);
}

/** Key names that would mean a secret reached the page. */
const SECRET_KEY = /salt|secret|password|passphrase|token|api_key|dsn|private_key|key_path|data_dir|bind_address/i;

describe('SettingsPage', () => {
  it('shows the privacy fields in plain language', async () => {
    await openPage();

    expect(setting('tracking_enabled')).toHaveTextContent(
      'Off: no fingerprints or visitor profiles are collected',
    );
    expect(setting('fingerprint_provider')).toHaveTextContent(
      'None (no fingerprint is collected)',
    );
    expect(setting('masking')).toHaveTextContent('Coarse for every role');
    expect(setting('coarse_ip_granularity')).toHaveTextContent(
      /first three numbers of an IPv4 address \(\/24\).*IPv6 address \(\/48\)/,
    );
    expect(setting('coarse_ip_granularity')).toHaveTextContent(
      'A full address is never stored or shown.',
    );
    expect(setting('identity_retention_days')).toHaveTextContent('90 days');
    expect(setting('audit_retention_days')).toHaveTextContent('365 days');
    // The wire tokens are translated, not shown raw.
    const main = screen.getByRole('main');
    expect(main).not.toHaveTextContent('ipv4_24_ipv6_48');
    expect(main).not.toHaveTextContent('identity_retention_days');
  });

  it('follows what the server reports', async () => {
    mockSettings.setPrivacy({
      tracking_enabled: true,
      fingerprint_provider: 'fingerprint_pro',
      identity_retention_days: 1,
      audit_retention_days: 0,
      coarse_ip_granularity: 'ipv4_16',
      masking: 'strict',
    });
    await openPage();

    expect(setting('tracking_enabled')).toHaveTextContent(
      'On: fingerprints and visitor profiles are collected',
    );
    expect(setting('fingerprint_provider')).toHaveTextContent(
      'Fingerprint Pro (verified on the server)',
    );
    expect(setting('identity_retention_days')).toHaveTextContent('1 day');
    expect(setting('audit_retention_days')).toHaveTextContent(
      'Not removed automatically',
    );
    // A value this build does not know is named as it is, never guessed.
    expect(setting('coarse_ip_granularity')).toHaveTextContent(
      'never a full address (granularity: ipv4_16)',
    );
    expect(setting('masking')).toHaveTextContent('strict');
  });

  it('shows the other allowlisted fields', async () => {
    await openPage();

    expect(setting('version')).toHaveTextContent('1.0.0');
    expect(setting('backend.metadata')).toHaveTextContent(
      'sqlite (links survive a restart)',
    );
    expect(setting('backend.cache')).toHaveTextContent('none');
    expect(setting('backend.analytics')).toHaveTextContent('noop');
    expect(setting('backend.rate_limit')).toHaveTextContent('disabled');
    expect(setting('base_domain')).toHaveTextContent('http://127.0.0.1:47812');
    expect(setting('generated_slug_length')).toHaveTextContent('7 characters');
    expect(setting('default_redirect_type')).toHaveTextContent('temporary');
    expect(setting('default_expiry_seconds')).toHaveTextContent('Never');
    expect(setting('allow_private_targets')).toHaveTextContent('Refused');
    expect(setting('analytics_enabled')).toHaveTextContent('On');
    expect(setting('max_request_body_bytes')).toHaveTextContent('65,536 bytes');
    expect(setting('max_request_target_length')).toHaveTextContent('2,048 bytes');
    expect(setting('request_id_max_length')).toHaveTextContent('64 bytes');
    expect(setting('read_only')).toHaveTextContent('Admin');
  });

  it('is read-only: no edit control, one GET and nothing else', async () => {
    const user = userEvent.setup();
    await openPage();
    const main = screen.getByRole('main');

    expect(within(main).queryAllByRole('textbox')).toEqual([]);
    expect(within(main).queryAllByRole('combobox')).toEqual([]);
    expect(within(main).queryAllByRole('checkbox')).toEqual([]);
    expect(within(main).queryAllByRole('switch')).toEqual([]);
    expect(main.querySelector('form, input, select, textarea')).toBeNull();
    expect(
      within(main)
        .getAllByRole('button')
        .map((button) => button.textContent),
    ).toEqual(['Refresh']);
    expect(main).toHaveTextContent('Nothing here can be changed in the console');

    await user.click(within(main).getByRole('button', { name: 'Refresh' }));
    await waitFor(() => {
      expect(mockBackend.requestsTo('GET', SETTINGS)).toHaveLength(2);
    });
    // Only reads, and only of the settings route.
    expect(
      mockBackend.requests.filter(
        (entry) => entry.method !== 'GET' || entry.path.includes('settings'),
      ),
    ).toHaveLength(2);
    expect(
      mockBackend.requests.filter((entry) => entry.method !== 'GET'),
    ).toEqual([]);
  });

  it('shows a read-only user the same page', async () => {
    await openPage({ as: 'read-only' });

    expect(setting('read_only')).toHaveTextContent('Read-only');
    expect(setting('identity_retention_days')).toHaveTextContent('90 days');
    expect(
      screen.getByRole('complementary', { name: 'Privacy notice' }),
    ).toBeInTheDocument();
  });

  it('holds no secret-like key and no digest, on screen or in the cache', async () => {
    const queryClient = createQueryClient();
    await openPage({ queryClient });

    const cached = queryClient
      .getQueryCache()
      .getAll()
      .filter((query) => query.queryKey[0] === 'settings')
      .map((query) => query.state.data);
    expect(cached).toHaveLength(1);
    const strings = reachableStrings(cached);
    expect(strings.filter((text) => SECRET_KEY.test(text))).toEqual([]);
    expect(strings.filter((text) => DIGEST_RUN.test(text))).toEqual([]);
    const html = screen.getByRole('main').outerHTML;
    expect(DIGEST_RUN.test(html)).toBe(false);
    // No shown VALUE names a secret (the intro text says none is sent).
    const values = Array.from(
      document.querySelectorAll('[data-testid^="setting-"]'),
      (node) => node.textContent ?? '',
    );
    expect(values.length).toBeGreaterThan(10);
    expect(values.filter((text) => SECRET_KEY.test(text))).toEqual([]);
    // The mock's body is the real allowlist: exactly these top-level keys.
    expect(Object.keys(DEFAULT_MOCK_SETTINGS)).toEqual([
      'version',
      'backend',
      'persistent',
      'read_only',
      'shortener',
      'privacy',
    ]);
  });

  it('refuses a body that carries a key beyond the allowlist', async () => {
    const leaked = ['f0', '0d'].join('').repeat(16);
    server.use(
      http.get(apiPath('/settings'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json({
          ...DEFAULT_MOCK_SETTINGS,
          privacy: { ...DEFAULT_MOCK_SETTINGS.privacy, hash_salt: leaked },
        });
      }),
    );
    renderApp('/admin/settings');

    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(screen.queryByTestId('setting-masking')).not.toBeInTheDocument();
    expect(document.body.innerHTML).not.toContain(leaked);
  });

  it('refuses a body without the privacy object', async () => {
    server.use(
      http.get(apiPath('/settings'), ({ request }) => {
        mockBackend.record(request);
        const { privacy, ...rest } = DEFAULT_MOCK_SETTINGS;
        void privacy;
        return HttpResponse.json(rest);
      }),
    );
    renderApp('/admin/settings');

    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(screen.queryByTestId('setting-version')).not.toBeInTheDocument();
  });

  it('reports a spent read budget with the time to wait', async () => {
    mockBackend.rateLimitReads(1);
    renderApp('/admin/settings');

    expect(await screen.findByText('Too many requests')).toBeInTheDocument();
    expect(
      screen.getByText(
        new RegExp(`Try again in ${String(MOCK_RETRY_AFTER_SECONDS)} s`),
      ),
    ).toBeInTheDocument();
    expect(mockBackend.requestsTo('GET', SETTINGS)).toHaveLength(1);
  });

  it('requests nothing without settings:read', async () => {
    renderApp('/admin/settings', {
      as: { username: 'carol', role: 'read-only', permissions: [] },
    });

    expect(
      await screen.findByText('Your role does not include settings.'),
    ).toBeInTheDocument();
    expect(mockBackend.requestsTo('GET', SETTINGS)).toHaveLength(0);
  });
});
