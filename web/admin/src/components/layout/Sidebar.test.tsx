import { screen, within } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { renderApp } from '../../test/renderApp';

const EXPECTED_NAV = [
  ['Dashboard', '/admin/dashboard'],
  ['Analytics Overview', '/admin/analytics/overview'],
  ['URL Pairs', '/admin/url-pairs'],
  ['Visitor Profiles', '/admin/visitor-profiles'],
  ['Fingerprints', '/admin/fingerprints'],
  ['IP Addresses', '/admin/ips'],
  ['Referrers', '/admin/referrers'],
  ['Console Users', '/admin/console-users'],
  ['Audit Log', '/admin/audit-log'],
  ['Exports', '/admin/exports'],
  ['Settings', '/admin/settings'],
] as const;

describe('Sidebar', () => {
  it('lists all eleven main navigation items in order for an admin', async () => {
    renderApp('/admin/dashboard');

    const nav = await screen.findByRole('navigation', {
      name: 'Main navigation',
    });
    const links = within(nav).getAllByRole('link');

    expect(links.map((link) => link.textContent)).toEqual(
      EXPECTED_NAV.map(([label]) => label),
    );
    expect(links.map((link) => link.getAttribute('href'))).toEqual(
      EXPECTED_NAV.map(([, href]) => href),
    );
  });

  it('marks only the current page link as current', async () => {
    renderApp('/admin/settings');

    const nav = await screen.findByRole('navigation', {
      name: 'Main navigation',
    });
    const current = within(nav)
      .getAllByRole('link')
      .filter((link) => link.getAttribute('aria-current') === 'page');

    expect(current).toHaveLength(1);
    expect(current[0]).toHaveTextContent('Settings');
  });

  it.each(EXPECTED_NAV)(
    'resolves the "%s" route inside the layout',
    async (label, href) => {
      renderApp(href);

      const main = await screen.findByRole('main');
      expect(
        within(main).getByRole('heading', { level: 1, name: label }),
      ).toBeInTheDocument();
    },
  );
});
