import { render, screen, within } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { DIGEST_RUN } from '../../test/leakScan';
import { mockBackend } from '../../test/msw/mockBackend';
import { renderApp } from '../../test/renderApp';
import { PRIVACY_NOTICE_SUMMARY, PrivacyNotice } from './PrivacyNotice';

function notice(): HTMLElement {
  return screen.getByRole('complementary', { name: 'Privacy notice' });
}

describe('PrivacyNotice', () => {
  it('states the accepted exact-count residual (T-231)', () => {
    render(<PrivacyNotice open />);

    // Always visible, even with the details closed.
    expect(notice()).toHaveTextContent(PRIVACY_NOTICE_SUMMARY);
    expect(PRIVACY_NOTICE_SUMMARY).toMatch(/counts are exact/);
    expect(PRIVACY_NOTICE_SUMMARY).toMatch(/small groups are not hidden/);

    const exact = within(notice()).getByText('Counts are exact');
    const text = exact.parentElement?.textContent ?? '';
    expect(text).toMatch(/small groups are neither hidden nor\s+rounded/);
    expect(text).toMatch(/several exports joined/);
    expect(text).toMatch(/can point to a\s+single person/);
  });

  it('says what is stored, what is coarse and what exports contain', () => {
    render(<PrivacyNotice open />);

    expect(
      within(notice())
        .getAllByRole('term')
        .map((term) => term.textContent),
    ).toEqual([
      'What is stored',
      'What is coarse',
      'Counts are exact',
      'What exports contain',
    ]);
    const text = notice().textContent ?? '';
    // Hash-only identifiers behind the console's own ids; nothing raw.
    expect(text).toMatch(/stored as keyed\s+hashes only/);
    expect(text).toMatch(/short ids of its own/);
    expect(text).toMatch(/raw fingerprint components/);
    expect(text).toMatch(/never shown and never exported/);
    // Coarse IP for every role.
    expect(text).toMatch(/network only \(IPv4\s+\/24, IPv6 \/48\), for every role/);
    // Exports: what each holds, and what the raw one leaves out.
    expect(text).toMatch(/counts per time bucket/);
    expect(text).toMatch(/links, not visitors/);
    expect(text).toMatch(/\(Admin only\)/);
    expect(text).toMatch(/without\s+any IP address, visitor or fingerprint id, or hash/);
    expect(text).toMatch(/recorded in the audit log/);
  });

  it('is closed by default and opens on request, with no other control', () => {
    const { rerender } = render(<PrivacyNotice />);
    const details = notice().querySelector('details');
    expect(details).not.toBeNull();
    expect(details?.open).toBe(false);
    expect(within(notice()).queryAllByRole('button')).toEqual([]);
    expect(within(notice()).queryAllByRole('link')).toEqual([]);
    expect(within(notice()).queryAllByRole('textbox')).toEqual([]);

    rerender(<PrivacyNotice open />);
    expect(notice().querySelector('details')?.open).toBe(true);
  });

  it('holds no digest-shaped value', () => {
    render(<PrivacyNotice open />);
    expect(DIGEST_RUN.test(notice().outerHTML)).toBe(false);
  });

  it.each([
    ['/admin/visitor-profiles', 'Visitor Profiles'],
    ['/admin/fingerprints', 'Fingerprints'],
    ['/admin/ips', 'IP Addresses'],
  ])('is shown on the identity page %s', async (path, heading) => {
    renderApp(path);
    await screen.findByRole('heading', { level: 1, name: heading });

    expect(notice()).toHaveTextContent(/counts are exact/);
  });

  it('is shown on an identity detail page', async () => {
    renderApp(`/admin/visitor-profiles/${'a1'.padEnd(32, '0')}`);
    await screen.findByRole('heading', { level: 1 });

    expect(notice()).toHaveTextContent(/counts are exact/);
  });

  it('is shown on the Exports and Settings pages, opened', async () => {
    const exportsView = renderApp('/admin/exports');
    await screen.findByRole('heading', { level: 1, name: 'Exports' });
    await screen.findByRole('button', { name: 'Start export' });
    expect(notice().querySelector('details')?.open).toBe(true);
    exportsView.unmount();

    renderApp('/admin/settings');
    await screen.findByTestId('setting-masking');
    expect(notice().querySelector('details')?.open).toBe(true);
  });

  it('sends nothing by itself', () => {
    render(<PrivacyNotice open />);
    expect(mockBackend.requests).toEqual([]);
  });
});
