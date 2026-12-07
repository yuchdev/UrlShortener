import { screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';

import {
  IDENTITY_ID_PATTERN,
  isIdentityId,
  shortIdentityId,
} from '../../model/identityId';
import { mockBackend } from '../../test/msw/mockBackend';
import { renderInRouter } from '../../test/renderInRouter';
import { MaskedIp } from './MaskedIp';
import { SensitiveValue } from './SensitiveValue';
import { SurrogateId } from './SurrogateId';

const XSS = '<img src=x onerror=alert(1)>';
// Built from a code point so the source holds no invisible character.
const RLO = String.fromCharCode(0x202e);
const ID = `a1${'0'.repeat(26)}beef`;

function noControls(container: HTMLElement) {
  // Nothing to press, toggle or expand: there is no second form.
  expect(within(container).queryAllByRole('button')).toEqual([]);
  expect(within(container).queryAllByRole('link')).toEqual([]);
  expect(within(container).queryAllByRole('checkbox')).toEqual([]);
  expect(within(container).queryAllByRole('switch')).toEqual([]);
}

describe('identity id grammar', () => {
  it('accepts exactly 32 lowercase hex digits', () => {
    expect(isIdentityId(ID)).toBe(true);
    expect(IDENTITY_ID_PATTERN.test('0123456789abcdef'.repeat(2))).toBe(true);
  });

  it.each([
    ['empty', ''],
    ['too short', 'a'.repeat(31)],
    ['too long', 'a'.repeat(33)],
    ['a digest', 'a'.repeat(64)],
    ['upper case', 'A'.repeat(32)],
    ['not hex', 'g'.repeat(32)],
    ['a trailing newline', `${'a'.repeat(32)}\n`],
    ['a path', `${'a'.repeat(30)}/b`],
    ['a dot segment', '..'],
    ['an encoded separator', `${'a'.repeat(29)}%2f`],
  ])('refuses %s', (_name, value) => {
    expect(isIdentityId(value)).toBe(false);
  });

  it.each([undefined, null, 32, {}, ['a'.repeat(32)]])(
    'refuses a non-string (%j)',
    (value) => {
      expect(isIdentityId(value)).toBe(false);
    },
  );

  it('shortens to the first eight characters', () => {
    expect(shortIdentityId(ID)).toBe('a1000000…');
  });
});

describe('MaskedIp', () => {
  it.each(['203.0.113.0/24', '2001:db8:1::/48'])(
    'renders the coarse network %s exactly as received, named a network',
    async (network) => {
      const view = await renderInRouter(() => <MaskedIp value={network} />);
      const root = view.getByTestId('route-root');
      expect(view.getByTestId('sensitive-value').textContent).toBe(network);
      // Named in words: for assistive technology and on screen.
      expect(root).toHaveTextContent(`Coarse network: ${network}`);
      expect(within(root).getByText('network')).toBeInTheDocument();
      expect(root.textContent).not.toMatch(/address/i);
      noControls(root);
    },
  );

  it('never completes, widens or reformats what it received', async () => {
    // Whatever the server sent is the text - even a value that is not a
    // well-formed network is not "repaired" into one.
    for (const value of ['203.0.113', '203.0.113.x', '203.0.113.0/24 ']) {
      const view = await renderInRouter(() => <MaskedIp value={value} />);
      expect(view.getByTestId('sensitive-value').textContent).toBe(value);
      // The whole output: the label, the received text, the word
      // "network" - no further digit, octet or prefix length.
      expect(view.getByTestId('route-root').textContent).toBe(
        `Coarse network: ${value}network`,
      );
      view.unmount();
    }
  });

  it.each([undefined, null, ''])(
    'shows "none recorded" for an absent value (%j) - a different path',
    async (value) => {
      const view = await renderInRouter(() => <MaskedIp value={value} />);
      const root = view.getByTestId('route-root');
      expect(root.querySelector('[data-state="absent"]')).not.toBeNull();
      expect(root).toHaveTextContent('No coarse network recorded');
      expect(view.queryByTestId('sensitive-value')).not.toBeInTheDocument();
      expect(root.textContent).not.toMatch(/null|undefined/);
      noControls(root);
    },
  );

  it('copies exactly the displayed network and offers nothing else', async () => {
    const user = userEvent.setup();
    const view = await renderInRouter(() => (
      <MaskedIp value="198.51.100.0/24" copyable />
    ));
    const buttons = view.getAllByRole('button');
    expect(buttons).toHaveLength(1);
    await user.click(
      view.getByRole('button', {
        name: 'Copy Coarse network 198.51.100.0/24',
      }),
    );
    expect(await view.findByText('Copied')).toBeInTheDocument();
    await expect(navigator.clipboard.readText()).resolves.toBe(
      view.getByTestId('sensitive-value').textContent,
    );
  });

  it('renders a hostile string as inert text', async () => {
    const view = await renderInRouter(() => (
      <MaskedIp value={`${XSS}${RLO}/24`} />
    ));
    const root = view.getByTestId('route-root');
    expect(root.querySelector('img')).toBeNull();
    expect(view.getByTestId('sensitive-value').textContent).toBe(
      `${XSS}<U+202E>/24`,
    );
  });
});

describe('SensitiveValue', () => {
  it('renders the received text unchanged, with its label for assistive technology', async () => {
    const view = await renderInRouter(() => (
      <SensitiveValue value="ExampleOS 1" label="Operating system" />
    ));
    expect(view.getByTestId('sensitive-value').textContent).toBe('ExampleOS 1');
    expect(view.getByTestId('route-root')).toHaveTextContent(
      'Operating system: ExampleOS 1',
    );
    noControls(view.getByTestId('route-root'));
  });

  it('keeps "not collected yet" and "none recorded" apart', async () => {
    const notCollected = await renderInRouter(() => (
      <SensitiveValue value={undefined} label="Coarse network" notCollected />
    ));
    const first = notCollected.getByTestId('route-root');
    expect(first.querySelector('[data-state="not-collected"]')).not.toBeNull();
    expect(first).toHaveTextContent('Coarse network: Not collected yet');
    notCollected.unmount();

    const absent = await renderInRouter(() => (
      <SensitiveValue value={undefined} label="Coarse network" />
    ));
    const second = absent.getByTestId('route-root');
    expect(second.querySelector('[data-state="absent"]')).not.toBeNull();
    expect(second).toHaveTextContent('No coarse network recorded');
    expect(second).not.toHaveTextContent('Not collected yet');
  });

  it('does not show a value while it is marked not collected', async () => {
    const view = await renderInRouter(() => (
      <SensitiveValue value="203.0.113.0/24" label="Coarse network" notCollected />
    ));
    expect(view.getByTestId('route-root')).not.toHaveTextContent('203.0.113');
  });

  it('copies the displayed text, hidden characters made visible', async () => {
    const user = userEvent.setup();
    const view = await renderInRouter(() => (
      <SensitiveValue value={`a${RLO}b`} label="Value" copyable />
    ));
    await user.click(view.getByRole('button', { name: 'Copy Value a<U+202E>b' }));
    expect(await view.findByText('Copied')).toBeInTheDocument();
    await expect(navigator.clipboard.readText()).resolves.toBe('a<U+202E>b');
  });
});

describe('SurrogateId', () => {
  it('shows the id shortened, links by the full id, and copies the full id', async () => {
    const user = userEvent.setup();
    const view = await renderInRouter(() => (
      <SurrogateId id={ID} kind="visitor" />
    ));
    const root = view.getByTestId('route-root');
    const link = view.getByRole('link', { name: 'Visitor profile a1000000…' });
    expect(link.textContent).toBe('a1000000…');
    expect(link.getAttribute('href')).toBe(`/visitor-profiles/${ID}`);
    // The full id is not on screen: only in the address and the copy.
    expect(root.textContent).not.toContain(ID);

    await user.click(
      view.getByRole('button', {
        name: 'Copy full ID of visitor profile a1000000…',
      }),
    );
    expect(await view.findByText('Copied')).toBeInTheDocument();
    await expect(navigator.clipboard.readText()).resolves.toBe(ID);
  });

  it.each([
    ['fingerprint', 'Fingerprint', '/fingerprints/'],
    ['ip', 'IP network', '/ips/'],
  ] as const)('links a %s id to its own page', async (kind, label, base) => {
    const view = await renderInRouter(() => (
      <SurrogateId id={ID} kind={kind} copyable={false} />
    ));
    expect(
      view
        .getByRole('link', { name: `${label} a1000000…` })
        .getAttribute('href'),
    ).toBe(`${base}${ID}`);
    expect(view.queryByRole('button')).not.toBeInTheDocument();
  });

  it('renders plain text when linking is off', async () => {
    const view = await renderInRouter(() => (
      <SurrogateId id={ID} kind="ip" link={false} copyable={false} />
    ));
    expect(view.queryByRole('link')).not.toBeInTheDocument();
    expect(view.getByTestId('route-root')).toHaveTextContent(
      'IP network a1000000…',
    );
  });

  it.each([
    ['a digest', 'ab'.repeat(32)],
    ['markup', XSS],
    ['a path', '../console-users'],
    ['upper case', 'A'.repeat(32)],
  ])(
    'neither links, copies nor echoes a value that is not a surrogate id (%s)',
    async (_name, value) => {
      const view = await renderInRouter(() => (
        <SurrogateId id={value} kind="visitor" />
      ));
      const root = view.getByTestId('route-root');
      expect(root).toHaveTextContent('Unrecognised ID');
      expect(view.queryByRole('link')).not.toBeInTheDocument();
      expect(view.queryByRole('button')).not.toBeInTheDocument();
      expect(root.innerHTML).not.toContain(value.slice(0, 8));
      expect(root.querySelector('img')).toBeNull();
    },
  );

  it('shows a dash with a text alternative for an absent id', async () => {
    const view = await renderInRouter(() => (
      <SurrogateId id={undefined} kind="fingerprint" />
    ));
    const root = view.getByTestId('route-root');
    expect(root).toHaveTextContent('No fingerprint');
    expect(view.queryByRole('link')).not.toBeInTheDocument();
    expect(view.queryByRole('button')).not.toBeInTheDocument();
  });

  it('requests nothing when rendered or hovered', async () => {
    const user = userEvent.setup();
    const view = await renderInRouter(() => (
      <SurrogateId id={ID} kind="fingerprint" />
    ));
    const before = mockBackend.requests.length;
    const link = view.getByRole('link');
    await user.hover(link);
    link.focus();
    await user.unhover(link);
    expect(mockBackend.requests).toHaveLength(before);
    expect(screen.queryByRole('tooltip')).not.toBeInTheDocument();
  });
});
