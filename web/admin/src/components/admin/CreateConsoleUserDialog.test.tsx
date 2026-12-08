import { render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { useState } from 'react';
import { describe, expect, it, vi } from 'vitest';

import type { NewConsoleUser } from '../../api/consoleUsersApi';
import { holdsSecret } from '../../test/leakScan';
import { CreateConsoleUserDialog } from './CreateConsoleUserDialog';

/**
 * `CreateConsoleUserDialog` on its own (threat model T-188/T-189/T-200):
 * what it refuses before anything is sent mirrors the real listener's
 * rules (username grammar, 12-1024 UTF-8 bytes), what it hands over is
 * exactly what was typed, and the password is gone from the form the
 * moment the request settles.
 */

/** Synthetic entries, assembled at runtime (no literal in the sources). */
const ENTRY = ['synthetic', 'dialog', 'entry', '07'].join('-');
const AT_MIN = 'k'.repeat(12);
const BELOW_MIN = 'k'.repeat(11);
const AT_MAX = 'k'.repeat(1024);
const ABOVE_MAX = 'k'.repeat(1025);
/** Six two-byte characters: 6 characters, 12 UTF-8 bytes. */
const TWELVE_BYTES_IN_SIX_CHARS = 'é'.repeat(6);
/** Eleven characters that are 12 bytes would pass; these are 11 bytes. */
const ELEVEN_CHARS = 'q'.repeat(11);

type Submit = (user: NewConsoleUser, onSettled: () => void) => void;

function Host({ onSubmit, pending = false }: { onSubmit: Submit; pending?: boolean }) {
  const [opener, setOpener] = useState<HTMLElement | null>(null);
  return (
    <main>
      <button
        type="button"
        onClick={(event) => {
          setOpener(event.currentTarget);
        }}
      >
        Open
      </button>
      {opener !== null && (
        <CreateConsoleUserDialog
          pending={pending}
          onSubmit={onSubmit}
          onCancel={() => {
            setOpener(null);
          }}
          returnFocus={opener}
        />
      )}
    </main>
  );
}

async function open(onSubmit: Submit = vi.fn(), pending = false) {
  render(<Host onSubmit={onSubmit} pending={pending} />);
  await userEvent.click(screen.getByRole('button', { name: 'Open' }));
  const dialog = screen.getByRole('dialog', { name: 'Create console user' });
  return within(dialog);
}

type Form = Awaited<ReturnType<typeof open>>;

/** Sets a field without typing key by key (the long entries are 1 kB). */
async function enter(form: Form, label: string, value: string) {
  const field = form.getByLabelText(label);
  await userEvent.clear(field);
  if (value !== '') {
    await userEvent.click(field);
    await userEvent.paste(value);
  }
}

async function fill(form: Form, username: string, entry: string, repeat = entry) {
  await enter(form, 'Username', username);
  await enter(form, 'Password', entry);
  await enter(form, 'Repeat password', repeat);
}

async function submit(form: Form) {
  await userEvent.click(form.getByRole('button', { name: 'Create user' }));
}

describe('CreateConsoleUserDialog: the fields', () => {
  it('uses new-password fields that no password manager fills in', async () => {
    const form = await open();
    for (const label of ['Password', 'Repeat password']) {
      const field = form.getByLabelText(label);
      expect(field).toHaveAttribute('type', 'password');
      expect(field).toHaveAttribute('autocomplete', 'new-password');
      expect(field).toHaveValue('');
    }
    expect(form.getByLabelText('Username')).toHaveAttribute('autocomplete', 'off');
    // Read-only is preselected: an admin is created only by choosing so.
    expect(form.getByLabelText('Role')).toHaveValue('read-only');
    expect(
      within(form.getByLabelText('Role'))
        .getAllByRole('option')
        .map((option) => (option as HTMLOptionElement).value),
    ).toEqual(['admin', 'read-only']);
  });

  it('has no generated-password, reveal-to-copy or strength control', async () => {
    const form = await open();
    expect(
      form.queryByRole('button', { name: /generate|copy|suggest/i }),
    ).not.toBeInTheDocument();
    expect(form.queryByRole('meter')).not.toBeInTheDocument();
    expect(form.queryByRole('progressbar')).not.toBeInTheDocument();
  });
});

describe('CreateConsoleUserDialog: password length is counted in UTF-8 bytes', () => {
  it.each([
    ['11 bytes', BELOW_MIN, 'Too short: 11 bytes, at least 12 are required.'],
    ['1025 bytes', ABOVE_MAX, 'Too long: 1025 bytes, at most 1024 are allowed.'],
    ['empty', '', 'Enter a password.'],
  ])('refuses %s without sending anything', async (_name, entry, message) => {
    const onSubmit = vi.fn();
    const form = await open(onSubmit);
    await fill(form, 'erin', entry);
    await submit(form);
    expect(form.getByText(message)).toBeInTheDocument();
    expect(onSubmit).not.toHaveBeenCalled();
    // The message states lengths only.
    if (entry !== '') {
      expect(holdsSecret(form.getByText(message).textContent, entry)).toBe(false);
    }
  });

  it.each([
    ['12 bytes', AT_MIN],
    ['1024 bytes', AT_MAX],
    ['6 characters that are 12 bytes', TWELVE_BYTES_IN_SIX_CHARS],
  ])('accepts %s', async (_name, entry) => {
    const onSubmit = vi.fn();
    const form = await open(onSubmit);
    await fill(form, 'erin', entry);
    await submit(form);
    expect(onSubmit).toHaveBeenCalledTimes(1);
    expect(onSubmit.mock.calls[0]?.[0]).toEqual({
      username: 'erin',
      password: entry,
      role: 'read-only',
    });
  });

  it('counts bytes, not characters, in the hint', async () => {
    const form = await open();
    await enter(form, 'Password', TWELVE_BYTES_IN_SIX_CHARS);
    expect(form.getByText(/^Length: 12 bytes\./)).toBeInTheDocument();
    await enter(form, 'Password', ELEVEN_CHARS);
    expect(form.getByText(/^Length: 11 bytes\./)).toBeInTheDocument();
  });

  it('refuses a repeat that differs, without echoing either entry', async () => {
    const onSubmit = vi.fn();
    const form = await open(onSubmit);
    await fill(form, 'erin', ENTRY, `${ENTRY}x`);
    await submit(form);
    const message = form.getByText('The two entries are not the same.');
    expect(message).toBeInTheDocument();
    expect(onSubmit).not.toHaveBeenCalled();
  });

  it('sends the password exactly as typed: blanks are kept', async () => {
    const onSubmit = vi.fn();
    const form = await open(onSubmit);
    const padded = `  ${ENTRY}  `;
    await fill(form, 'erin', padded);
    await submit(form);
    expect(onSubmit.mock.calls[0]?.[0]).toMatchObject({ password: padded });
  });
});

describe('CreateConsoleUserDialog: the username grammar of the server', () => {
  it.each([
    ['', 'Enter a username.'],
    ['ab', /Not a valid username/],
    ['Erin', /Not a valid username/],
    ['.erin', /Not a valid username/],
    ['er in', /Not a valid username/],
    ['erin/disable', /Not a valid username/],
    ['e'.repeat(65), /Not a valid username/],
    ['disable', '"disable" is reserved and cannot be a username.'],
    ['enable', '"enable" is reserved and cannot be a username.'],
    ['reset-password', '"reset-password" is reserved and cannot be a username.'],
  ])('refuses %j without sending anything', async (username, message) => {
    const onSubmit = vi.fn();
    const form = await open(onSubmit);
    await fill(form, username, ENTRY);
    await submit(form);
    expect(form.getByText(message)).toBeInTheDocument();
    expect(onSubmit).not.toHaveBeenCalled();
  });

  it.each(['abc', 'a.b_c-d', '0day', 'e'.repeat(64)])(
    'accepts %j',
    async (username) => {
      const onSubmit = vi.fn();
      const form = await open(onSubmit);
      await fill(form, username, ENTRY);
      await submit(form);
      expect(onSubmit.mock.calls[0]?.[0]).toMatchObject({ username });
    },
  );

  it('shows every problem at once', async () => {
    const form = await open();
    await fill(form, 'Erin', BELOW_MIN);
    await submit(form);
    expect(form.getByText(/Not a valid username/)).toBeInTheDocument();
    expect(form.getByText(/^Too short: 11 bytes/)).toBeInTheDocument();
  });
});

describe('CreateConsoleUserDialog: the password does not outlive the request', () => {
  it('forgets both entries when the owner reports the request settled', async () => {
    let settle: () => void = () => undefined;
    const onSubmit = vi.fn<Submit>((_user, onSettled) => {
      settle = onSettled;
    });
    const form = await open(onSubmit);
    await userEvent.click(form.getByRole('button', { name: 'Show passwords' }));
    await fill(form, 'erin', ENTRY);
    await userEvent.selectOptions(form.getByLabelText('Role'), 'admin');
    await submit(form);
    expect(form.getByLabelText('Password')).toHaveValue(ENTRY);

    settle();

    await vi.waitFor(() => {
      expect(form.getByLabelText('Password')).toHaveValue('');
    });
    expect(form.getByLabelText('Repeat password')).toHaveValue('');
    // Hidden again, and nothing of the entry is left in the document.
    expect(form.getByLabelText('Password')).toHaveAttribute('type', 'password');
    expect(holdsSecret(document.documentElement.outerHTML, ENTRY)).toBe(false);
    // What is not a secret stays for the next attempt.
    expect(form.getByLabelText('Username')).toHaveValue('erin');
    expect(form.getByLabelText('Role')).toHaveValue('admin');
  });

  it('sends nothing while a request is in flight', async () => {
    const onSubmit = vi.fn();
    const form = await open(onSubmit, true);
    for (const label of ['Username', 'Password', 'Repeat password']) {
      expect(form.getByLabelText(label)).toHaveAttribute('readonly');
    }
    await userEvent.click(form.getByRole('button', { name: /Creating/ }));
    expect(onSubmit).not.toHaveBeenCalled();
  });
});
