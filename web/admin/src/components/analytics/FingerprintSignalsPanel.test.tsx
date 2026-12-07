import { within } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import {
  FINGERPRINT_SIGNAL_LABELS,
  FINGERPRINT_SIGNAL_NAMES,
} from '../../model/fingerprint';
import {
  RISK_REASON_CODES,
  RISK_REASON_LABELS,
  riskReasonLabel,
} from '../../model/riskReasons';
import { mockBackend } from '../../test/msw/mockBackend';
import { renderInRouter } from '../../test/renderInRouter';
import { FingerprintSignalsPanel } from './FingerprintSignalsPanel';
import {
  IdentityTimeline,
  type IdentityTimelineEntry,
} from './IdentityTimeline';
import { ClientReportedNote, ProviderLabel } from './ProviderLabel';
import { RiskReasonsList, RiskSummary } from './RiskReasonsList';

const XSS = '<img src=x onerror=alert(1)>';
const RLO = String.fromCharCode(0x202e);
const FP_ID = `f1${'0'.repeat(29)}1`;
const IP_ID = `c1${'0'.repeat(29)}2`;

describe('FingerprintSignalsPanel', () => {
  it('pins the allowlist of the spec', () => {
    expect([...FINGERPRINT_SIGNAL_NAMES]).toEqual([
      'browser_family',
      'browser_major_version',
      'os_family',
      'device_class',
      'confidence',
      'bot',
      'incognito',
      'vpn',
      'proxy',
      'tor',
      'relay',
      'datacenter',
      'tampering',
      'tampering_confidence',
      'anomaly_score',
      'anti_detect_browser',
      'virtual_machine',
      'developer_tools',
    ]);
  });

  it('renders every allowlisted signal under its label, value as received', async () => {
    const signals = FINGERPRINT_SIGNAL_NAMES.map((name, index) => ({
      name,
      value: `value-${String(index)}`,
    }));
    const view = await renderInRouter(() => (
      <FingerprintSignalsPanel signals={signals} />
    ));
    const list = view.getByLabelText('Fingerprint signals');
    const terms = within(list).getAllByRole('term');
    expect(terms.map((term) => term.textContent)).toEqual(
      FINGERPRINT_SIGNAL_NAMES.map((name) => FINGERPRINT_SIGNAL_LABELS[name]),
    );
    expect(
      within(list)
        .getAllByRole('definition')
        .map((definition) => definition.textContent),
    ).toEqual(signals.map((signal) => signal.value));
    expect(view.queryByRole('note')).not.toBeInTheDocument();
  });

  it('shows signals in the allowlist order whatever order they arrive in', async () => {
    const view = await renderInRouter(() => (
      <FingerprintSignalsPanel
        signals={[
          { name: 'vpn', value: 'true' },
          { name: 'browser_family', value: 'ExampleBrowser' },
        ]}
      />
    ));
    expect(
      view.getAllByRole('term').map((term) => term.textContent),
    ).toEqual(['Browser family', 'VPN']);
  });

  it.each([
    ['absent', undefined],
    ['empty', []],
  ])('says "no signals recorded" for %s signals, without an error', async (_name, signals) => {
    const view = await renderInRouter(() => (
      <FingerprintSignalsPanel signals={signals} />
    ));
    expect(
      view.getByText('No signals recorded for this fingerprint.'),
    ).toBeInTheDocument();
    expect(view.queryByRole('alert')).not.toBeInTheDocument();
    expect(view.queryByLabelText('Fingerprint signals')).not.toBeInTheDocument();
  });

  it('never renders an entry outside the allowlist - neither name nor value', async () => {
    const view = await renderInRouter(() => (
      <FingerprintSignalsPanel
        signals={[
          { name: 'os_family', value: 'ExampleOS' },
          { name: 'canvas_hash', value: 'raw-canvas-component' },
          { name: 'webgl', value: 'raw-webgl-component' },
          { name: '__proto__', value: 'x' },
        ]}
      />
    ));
    const root = view.getByTestId('route-root');
    expect(view.getAllByRole('term').map((term) => term.textContent)).toEqual([
      'Operating system family',
    ]);
    expect(root.textContent).not.toMatch(/canvas|webgl|raw-|__proto__/);
    expect(view.getByRole('note')).toHaveTextContent(
      '3 entries with unrecognised names are not shown.',
    );
  });

  it('words a stored flag "1" / "0" as "Yes" / "No", and nothing else', async () => {
    const view = await renderInRouter(() => (
      <FingerprintSignalsPanel
        signals={[
          { name: 'bot', value: '1' },
          { name: 'vpn', value: '0' },
          // Not a flag value: as received.
          { name: 'tor', value: 'true' },
          // Not flag signals: "1" and "0" stay numbers.
          { name: 'anomaly_score', value: '1' },
          { name: 'confidence', value: '0' },
          { name: 'browser_major_version', value: '1' },
        ]}
      />
    ));
    expect(
      view.getAllByRole('term').map((term) => term.textContent),
    ).toEqual([
      'Browser major version',
      'Confidence',
      'Bot',
      'VPN',
      'Tor',
      'Anomaly score',
    ]);
    expect(
      view.getAllByRole('definition').map((item) => item.textContent),
    ).toEqual(['1', '0', 'Yes', 'No', 'true', '1']);
  });

  it('shows an entry that repeats an earlier one exactly once, and keeps differing values', async () => {
    // The server records the signals of every event of a fingerprint.
    const view = await renderInRouter(() => (
      <FingerprintSignalsPanel
        signals={[
          { name: 'bot', value: '0' },
          { name: 'browser_major_version', value: '120' },
          { name: 'bot', value: '0' },
          { name: 'browser_major_version', value: '121' },
          { name: 'bot', value: '0' },
          { name: 'webgl', value: 'raw' },
        ]}
      />
    ));
    expect(
      view.getAllByRole('term').map((term) => term.textContent),
    ).toEqual(['Browser major version', 'Browser major version', 'Bot']);
    expect(
      view.getAllByRole('definition').map((item) => item.textContent),
    ).toEqual(['120', '121', 'No']);
    // Repeats are not "unrecognised": only the foreign name is counted.
    expect(view.getByRole('note')).toHaveTextContent(
      '1 entry with an unrecognised name is not shown.',
    );
  });

  it('renders a hostile value as inert text with hidden characters visible', async () => {
    const view = await renderInRouter(() => (
      <FingerprintSignalsPanel
        signals={[{ name: 'browser_family', value: `${XSS}${RLO}` }]}
      />
    ));
    const root = view.getByTestId('route-root');
    expect(root.querySelector('img')).toBeNull();
    expect(view.getByRole('definition').textContent).toBe(`${XSS}<U+202E>`);
  });
});

describe('ProviderLabel', () => {
  it.each([
    ['thumbmark', true],
    ['noop', true],
    ['fingerprint_pro', false],
    ['', false],
    ['THUMBMARK', false],
  ])('labels %j as client-reported: %j', async (provider, reported) => {
    const view = await renderInRouter(() => (
      <>
        <ProviderLabel provider={provider} />
        <ClientReportedNote provider={provider} />
      </>
    ));
    expect(view.queryByText('Client-reported') !== null).toBe(reported);
    expect(view.queryByRole('note') !== null).toBe(reported);
  });

  it('renders a hostile provider name as inert text', async () => {
    const view = await renderInRouter(() => <ProviderLabel provider={XSS} />);
    const root = view.getByTestId('route-root');
    expect(root.querySelector('img')).toBeNull();
    expect(root).toHaveTextContent(XSS);
  });
});

describe('RiskReasonsList', () => {
  it('treats zero reasons as a normal state', async () => {
    for (const reasons of [undefined, []]) {
      const view = await renderInRouter(() => (
        <RiskReasonsList reasons={reasons} />
      ));
      expect(view.getByText('No risk reasons recorded.')).toBeInTheDocument();
      expect(view.queryByRole('alert')).not.toBeInTheDocument();
      expect(view.queryByRole('list')).not.toBeInTheDocument();
      view.unmount();
    }
  });

  it('renders one reason', async () => {
    const view = await renderInRouter(() => (
      <RiskReasonsList reasons={['vpn_detected']} />
    ));
    const items = within(view.getByRole('list', { name: 'Risk reasons' }))
      .getAllByRole('listitem')
      .map((item) => item.textContent);
    expect(items).toEqual(['vpn_detected']);
  });

  it('words every reason the analyzer emits, and shows any other code verbatim', async () => {
    const view = await renderInRouter(() => (
      <RiskReasonsList reasons={[...RISK_REASON_CODES, 'brand_new_reason', 'constructor']} />
    ));
    const items = within(view.getByRole('list', { name: 'Risk reasons' }))
      .getAllByRole('listitem')
      .map((item) => item.textContent);
    expect(items).toEqual([
      ...RISK_REASON_CODES.map((code) => RISK_REASON_LABELS[code]),
      'brand_new_reason',
      'constructor',
    ]);
    // A sentence each: no code is shown where a wording exists.
    for (const code of RISK_REASON_CODES) {
      expect(RISK_REASON_LABELS[code]).not.toMatch(/_/);
      expect(riskReasonLabel(code)).toBe(RISK_REASON_LABELS[code]);
    }
    expect(riskReasonLabel('toString')).toBeUndefined();
    expect(new Set(Object.values(RISK_REASON_LABELS)).size).toBe(
      RISK_REASON_CODES.length,
    );
  });

  it('renders many reasons in the server order, repeats included, as text', async () => {
    const reasons = ['vpn_detected', XSS, 'vpn_detected', `a${RLO}b`];
    const view = await renderInRouter(() => (
      <RiskReasonsList reasons={reasons} />
    ));
    const list = view.getByRole('list', { name: 'Risk reasons' });
    expect(
      within(list)
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual(['vpn_detected', XSS, 'vpn_detected', 'a<U+202E>b']);
    expect(list.querySelector('img')).toBeNull();
  });

  it('writes the risk level out and shows the score as stored', async () => {
    const view = await renderInRouter(() => (
      <RiskSummary level="high" score={62.5} />
    ));
    const group = view.getByRole('group', { name: 'Risk' });
    // Words, not colour alone; the number unformatted.
    expect(group).toHaveTextContent('High risk');
    expect(group).toHaveTextContent('Score 62.5');
    // The level is the headline: it comes first.
    expect(group.textContent).toBe('High riskScore 62.5');
    expect(group.querySelector('[data-tone="danger"]')).not.toBeNull();
  });

  it('shows an unknown level verbatim, as text', async () => {
    const view = await renderInRouter(() => (
      <RiskSummary level={XSS} score={0} />
    ));
    const group = view.getByRole('group', { name: 'Risk' });
    expect(group).toHaveTextContent(XSS);
    expect(group.querySelector('img')).toBeNull();
    expect(group.querySelector('[data-tone="neutral"]')).not.toBeNull();
  });
});

describe('IdentityTimeline', () => {
  const entries: IdentityTimelineEntry[] = [
    {
      kind: 'event',
      at: 1_793_000_100,
      slug: 'promo',
      risk_level: 'medium',
      referrer: 'https://news.example',
    },
    { kind: 'regeneration', at: 1_793_000_400, fingerprint_id: FP_ID },
    {
      kind: 'ip',
      // An RFC 3339 time among epoch seconds: the oldest entry.
      at: '2026-01-01T08:00:00Z',
      id: IP_ID,
      ip_coarse: '203.0.113.0/24',
    },
    { kind: 'fingerprint', at: 1_793_000_300, id: FP_ID, provider: 'thumbmark' },
    { kind: 'event', at: 1_793_000_200, slug: 'launch', risk_level: 'low' },
  ];

  it('orders a mixed feed newest first', async () => {
    const view = await renderInRouter(() => (
      <IdentityTimeline entries={entries} />
    ));
    const items = within(view.getByRole('list', { name: 'Timeline' }))
      .getAllByRole('listitem');
    expect(items.map((item) => item.getAttribute('data-kind'))).toEqual([
      'regeneration',
      'fingerprint',
      'event',
      'event',
      'ip',
    ]);
    expect(items[2]).toHaveTextContent('launch');
    expect(items[3]).toHaveTextContent('promo');
    expect(items[4]).toHaveTextContent('Coarse network: 203.0.113.0/24');
    // Each entry carries a machine-readable time.
    for (const item of items) {
      expect(item.querySelector('time')).not.toBeNull();
    }
  });

  it('refers to records by surrogate id and to links by slug, and requests nothing', async () => {
    const view = await renderInRouter(() => (
      <IdentityTimeline entries={entries} />
    ));
    const before = mockBackend.requests.length;
    const hrefs = view
      .getAllByRole('link')
      .map((link) => link.getAttribute('href'));
    expect(hrefs).toEqual([
      `/fingerprints/${FP_ID}`,
      `/fingerprints/${FP_ID}`,
      '/url-pairs/launch',
      '/url-pairs/promo',
      `/ips/${IP_ID}`,
    ]);
    expect(mockBackend.requests).toHaveLength(before);
  });

  it('renders untrusted strings as text and never links a referrer', async () => {
    const hostile = `javascript:alert(1)//${XSS}${RLO}`;
    const view = await renderInRouter(() => (
      <IdentityTimeline
        entries={[
          {
            kind: 'event',
            at: 1_793_000_100,
            slug: '../../login',
            risk_level: XSS,
            referrer: hostile,
          },
          { kind: 'fingerprint', at: 1_793_000_000, id: FP_ID, provider: XSS },
        ]}
      />
    ));
    const list = view.getByRole('list', { name: 'Timeline' });
    expect(list.querySelector('img')).toBeNull();
    expect(list).toHaveTextContent(`javascript:alert(1)//${XSS}<U+202E>`);
    // The only link is the fingerprint's: neither the referrer nor the
    // malformed slug became one.
    expect(
      within(list)
        .getAllByRole('link')
        .map((link) => link.getAttribute('href')),
    ).toEqual([`/fingerprints/${FP_ID}`]);
    expect(list.innerHTML).not.toMatch(/href="javascript/i);
  });

  it('puts entries with an unreadable time last and says so', async () => {
    const view = await renderInRouter(() => (
      <IdentityTimeline
        entries={[
          { kind: 'event', at: 'not-a-time', slug: 'promo', risk_level: 'low' },
          { kind: 'event', at: 1_793_000_100, slug: 'launch', risk_level: 'low' },
        ]}
      />
    ));
    const items = view.getAllByRole('listitem');
    expect(items[0]).toHaveTextContent('launch');
    expect(items[1]).toHaveTextContent('not-a-time');
  });

  it('states that there is nothing to show', async () => {
    const view = await renderInRouter(() => <IdentityTimeline entries={[]} />);
    expect(view.getByText('No activity to show.')).toBeInTheDocument();
    expect(view.queryByRole('list')).not.toBeInTheDocument();
  });
});
