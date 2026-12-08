import { screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { http, HttpResponse } from 'msw';
import { describe, expect, it, vi } from 'vitest';

import { USERNAME_TAKEN_MESSAGE } from '../api/consoleUsersApi';
import { createQueryClient } from '../app/providers';
import type { ConsoleUser } from '../model/consoleUser';
import {
  LAST_ADMIN_MESSAGE,
  makeConsoleUser,
  mockConsoleUsers,
} from '../test/msw/consoleUsers';
import { apiPath } from '../test/msw/handlers';
import {
  MOCK_MUTATION_RETRY_AFTER_SECONDS,
  MOCK_PASSPHRASE,
  MOCK_RETRY_AFTER_SECONDS,
  mockBackend,
  READ_ONLY_IDENTITY,
} from '../test/msw/mockBackend';
import { server } from '../test/msw/server';
import { renderApp, type RenderAppOptions } from '../test/renderApp';
import { expectSecretNowhere } from '../test/secretScan';

const API = '/admin/api/v1';
const USERS = `${API}/console-users`;

/** Synthetic passwords, assembled at runtime (no literal in the sources). */
const ENTRY = ['synthetic', 'console', 'entry', '01'].join('-');
const OTHER_ENTRY = ['another', 'synthetic', 'entry', '02'].join('-');

async function openPage(options: RenderAppOptions = {}) {
  const view = renderApp('/admin/console-users', options);
  await screen.findByRole('table', { name: 'Console users' });
  return view;
}

function rowOf(name: string): HTMLElement {
  const row = screen
    .getByRole('button', { name: `Reset password of ${name}` })
    .closest('tr');
  if (row === null) {
    throw new Error(`no row for ${name}`);
  }
  return row;
}

function hasRow(name: string): boolean {
  return (
    screen.queryByRole('button', { name: `Reset password of ${name}` }) !== null
  );
}

function listRequests() {
  return mockBackend.requestsTo('GET', USERS);
}

/** Every mutating request any console-user route received. */
function changeRequests() {
  return mockBackend.requests.filter(
    (entry) => entry.method !== 'GET' && entry.path.startsWith(USERS),
  );
}

function paramsOf(path: string): URLSearchParams {
  return new URL(path, 'http://console.test').searchParams;
}

function navLabels(): (string | null)[] {
  const nav = screen.getByRole('navigation', { name: 'Main navigation' });
  return within(nav)
    .getAllByRole('link')
    .map((link) => link.textContent);
}

async function openCreate() {
  await userEvent.click(screen.getByRole('button', { name: 'Create user' }));
  return screen.getByRole('dialog', { name: 'Create console user' });
}

/** Fills the create dialog; `repeat` defaults to the same password. */
async function fillCreate(
  dialog: HTMLElement,
  username: string,
  password: string,
  repeat = password,
) {
  const form = within(dialog);
  if (username !== '') {
    await userEvent.type(form.getByLabelText('Username'), username);
  }
  if (password !== '') {
    await userEvent.type(form.getByLabelText('Password'), password);
  }
  if (repeat !== '') {
    await userEvent.type(form.getByLabelText('Repeat password'), repeat);
  }
}

function confirmButton(dialog: HTMLElement, name: string | RegExp) {
  return within(dialog).getByRole('button', { name });
}

function status(): HTMLElement {
  return screen.getByTestId('console-user-status');
}

describe('Console users: list', () => {
  it('shows the users, requested with paging parameters only', async () => {
    await openPage();

    const table = screen.getByRole('table', { name: 'Console users' });
    expect(
      within(table)
        .getAllByRole('columnheader')
        .map((cell) => (cell.textContent ?? '').replace('↕', '')),
    ).toEqual([
      'Username',
      'Role',
      'Created At',
      'Last Login',
      'Status',
      'Actions',
    ]);

    const [request] = listRequests();
    expect(listRequests()).toHaveLength(1);
    expect([...paramsOf(request?.path ?? '').keys()].sort()).toEqual([
      'page',
      'page_size',
    ]);

    const alice = within(rowOf('alice'));
    expect(alice.getByText('alice')).toBeInTheDocument();
    expect(alice.getByText('You')).toBeInTheDocument();
    expect(alice.getByText('Admin')).toBeInTheDocument();
    expect(alice.getByText('Active')).toBeInTheDocument();

    const bob = within(rowOf('bob'));
    expect(bob.queryByText('You')).not.toBeInTheDocument();
    expect(bob.getByText('Read-only')).toBeInTheDocument();
    // No `last_login_at` on the wire: never signed in.
    expect(bob.getByText('Never')).toBeInTheDocument();
    expect(bob.getByRole('button', { name: 'Disable bob' })).toBeInTheDocument();

    const dave = within(rowOf('dave'));
    expect(dave.getByText('Disabled')).toBeInTheDocument();
    expect(dave.getByRole('button', { name: 'Enable dave' })).toBeInTheDocument();
    expect(
      dave.queryByRole('button', { name: 'Disable dave' }),
    ).not.toBeInTheDocument();
  });

  it('pages on the server', async () => {
    mockConsoleUsers.seed([
      makeConsoleUser(0, { username: 'alice', role: 'admin' }),
      ...Array.from({ length: 59 }, (_, index) => makeConsoleUser(index + 1)),
    ]);
    await openPage();
    expect(screen.getByText('Showing 1–50 of 60')).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Next' }));
    expect(await screen.findByText('Showing 51–60 of 60')).toBeInTheDocument();
    const last = listRequests().at(-1);
    expect(paramsOf(last?.path ?? '').get('page')).toBe('2');
    expect(paramsOf(last?.path ?? '').get('page_size')).toBe('50');
    expect(hasRow('user-059')).toBe(true);
    expect(hasRow('alice')).toBe(false);
  });

  it('sorts on the server, and only when the operator asks', async () => {
    await openPage();
    await userEvent.click(screen.getByRole('button', { name: /^Username/ }));

    await waitFor(() => {
      expect(listRequests()).toHaveLength(2);
    });
    const params = paramsOf(listRequests()[1]?.path ?? '');
    expect(params.get('sort_by')).toBe('username');
    expect(params.get('sort_direction')).toBe('desc');
    await waitFor(() => {
      expect(
        screen.getByRole('columnheader', { name: /Username/ }),
      ).toHaveAttribute('aria-sort', 'descending');
    });
  });

  it('refuses a summary that carries anything beyond the documented keys', async () => {
    mockConsoleUsers.seed([
      {
        ...makeConsoleUser(1, { username: 'alice', role: 'admin' }),
        password_hash: 'pbkdf2-material',
      } as ConsoleUser,
    ]);
    renderApp('/admin/console-users');

    expect(await screen.findByText('Unexpected response')).toBeInTheDocument();
    expect(screen.queryByText(/pbkdf2/)).not.toBeInTheDocument();
    expect(document.body.innerHTML).not.toContain('pbkdf2');
  });

  it('keeps the rows and says when to retry after a 429 on refresh', async () => {
    await openPage();
    mockBackend.rateLimitReads(1);
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));

    expect(
      await screen.findByText(
        `This session sent too many requests. Try again in ${String(MOCK_RETRY_AFTER_SECONDS)} s.`,
      ),
    ).toBeInTheDocument();
    expect(hasRow('alice')).toBe(true);
    expect(hasRow('bob')).toBe(true);
    // Nothing polls: the failed refresh is the last request.
    expect(listRequests()).toHaveLength(2);
  });
});

describe('Console users: create', () => {
  it('opens a labelled dialog on the username field with hidden passwords', async () => {
    await openPage();
    const dialog = await openCreate();
    const form = within(dialog);

    expect(dialog).toHaveAttribute('aria-modal', 'true');
    const username = form.getByLabelText('Username');
    expect(username).toHaveFocus();
    expect(username).toHaveAccessibleDescription(/3 to 64 characters/);

    for (const label of ['Password', 'Repeat password']) {
      const field = form.getByLabelText(label);
      expect(field).toHaveAttribute('type', 'password');
      expect(field).toHaveAttribute('autocomplete', 'new-password');
      expect(field).toHaveValue('');
    }
    expect(form.getByLabelText('Password')).toHaveAccessibleDescription(
      /Length: 0 bytes\. Allowed: 12 to 1024 bytes/,
    );

    // Exactly the two roles; read-only unless the operator chooses admin.
    const role = form.getByLabelText('Role');
    expect(
      within(role)
        .getAllByRole('option')
        .map((option) => [option.getAttribute('value'), option.textContent]),
    ).toEqual([
      ['admin', 'Admin'],
      ['read-only', 'Read-only'],
    ]);
    expect(role).toHaveValue('read-only');
  });

  it('shows the passwords only while "Show passwords" is pressed', async () => {
    await openPage();
    const dialog = await openCreate();
    const form = within(dialog);
    const toggle = form.getByRole('button', { name: 'Show passwords' });
    expect(toggle).toHaveAttribute('aria-pressed', 'false');

    await userEvent.click(toggle);
    expect(toggle).toHaveAttribute('aria-pressed', 'true');
    expect(form.getByLabelText('Password')).toHaveAttribute('type', 'text');
    expect(form.getByLabelText('Repeat password')).toHaveAttribute(
      'type',
      'text',
    );
    // Still not a field a password manager may fill with a saved one.
    expect(form.getByLabelText('Password')).toHaveAttribute(
      'autocomplete',
      'new-password',
    );

    await userEvent.click(toggle);
    expect(form.getByLabelText('Password')).toHaveAttribute('type', 'password');
  });

  it('counts the length live, in bytes', async () => {
    await openPage();
    const dialog = await openCreate();
    const field = within(dialog).getByLabelText('Password');
    await userEvent.type(field, 'éé€');
    // 3 characters, 2 + 2 + 3 bytes.
    expect(field).toHaveAccessibleDescription(/Length: 7 bytes\./);
  });

  it('validates before sending: empty form', async () => {
    await openPage();
    const dialog = await openCreate();
    await userEvent.click(confirmButton(dialog, 'Create user'));

    const form = within(dialog);
    const username = form.getByLabelText('Username');
    expect(username).toHaveAttribute('aria-invalid', 'true');
    expect(username).toHaveAccessibleDescription(/Enter a username\./);
    const password = form.getByLabelText('Password');
    expect(password).toHaveAttribute('aria-invalid', 'true');
    expect(password).toHaveAccessibleDescription(/Enter a password\./);
    expect(changeRequests()).toHaveLength(0);
  });

  it.each([
    ['an upper-case letter', 'Erin'],
    ['two characters', 'er'],
    ['a leading dot', '.erin'],
    ['a space', 'er in'],
  ])('refuses a username with %s, saying what is allowed', async (_, name) => {
    await openPage();
    const dialog = await openCreate();
    await fillCreate(dialog, name, ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));

    expect(
      within(dialog).getByLabelText('Username'),
    ).toHaveAccessibleDescription(
      /Not a valid username\. Use 3 to 64 characters: lower-case letters \(a-z\), digits/,
    );
    expect(changeRequests()).toHaveLength(0);
  });

  it('refuses a reserved username', async () => {
    await openPage();
    const dialog = await openCreate();
    await fillCreate(dialog, 'reset-password', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));
    expect(
      within(dialog).getByLabelText('Username'),
    ).toHaveAccessibleDescription(/reserved/);
    expect(changeRequests()).toHaveLength(0);
  });

  it('refuses a password one byte short, counting bytes', async () => {
    await openPage();
    const dialog = await openCreate();
    // 11 bytes in 11 characters.
    await fillCreate(dialog, 'erin', 'x'.repeat(11));
    await userEvent.click(confirmButton(dialog, 'Create user'));
    expect(
      within(dialog).getByLabelText('Password'),
    ).toHaveAccessibleDescription(
      /Too short: 11 bytes, at least 12 are required\./,
    );
    expect(changeRequests()).toHaveLength(0);
  });

  it('accepts six two-byte characters: twelve bytes', async () => {
    await openPage();
    const dialog = await openCreate();
    const multibyte = 'é'.repeat(6);
    await fillCreate(dialog, 'erin', multibyte);
    await userEvent.click(confirmButton(dialog, 'Create user'));

    expect(await screen.findByText('User erin created.')).toBeInTheDocument();
    expect(mockConsoleUsers.mutations.at(-1)?.body).toEqual({
      username: 'erin',
      password: multibyte,
      role: 'read-only',
    });
  });

  it('refuses a confirmation that differs', async () => {
    await openPage();
    const dialog = await openCreate();
    await fillCreate(dialog, 'erin', ENTRY, OTHER_ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));

    const repeat = within(dialog).getByLabelText('Repeat password');
    expect(repeat).toHaveAttribute('aria-invalid', 'true');
    expect(repeat).toHaveAccessibleDescription(
      'The two entries are not the same.',
    );
    expect(changeRequests()).toHaveLength(0);
    // No message repeats either entry.
    expect(dialog.textContent).not.toContain(ENTRY);
    expect(dialog.textContent).not.toContain(OTHER_ENTRY);
  });

  it('creates with exactly the declared body, then refetches and resets', async () => {
    await openPage();
    const trigger = screen.getByRole('button', { name: 'Create user' });
    const dialog = await openCreate();
    // Blanks are part of the password: nothing is trimmed.
    const spaced = `  ${ENTRY} `;
    await fillCreate(dialog, 'erin', spaced);
    await userEvent.selectOptions(
      within(dialog).getByLabelText('Role'),
      'admin',
    );
    await userEvent.click(confirmButton(dialog, 'Create user'));

    expect(await screen.findByText('User erin created.')).toBeInTheDocument();
    expect(status()).toHaveAttribute('role', 'status');
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(trigger).toHaveFocus();

    expect(mockConsoleUsers.mutations).toEqual([
      {
        method: 'POST',
        path: '/console-users',
        body: { username: 'erin', password: spaced, role: 'admin' },
        status: 200,
      },
    ]);
    const [request] = changeRequests();
    expect(request?.headers.get('Content-Type')).toBe('application/json');
    expect(request?.headers.get('X-CSRF-Token')).toBe(mockBackend.csrf);

    // The list was read again and shows the server's row.
    expect(listRequests()).toHaveLength(2);
    expect(within(rowOf('erin')).getByText('Admin')).toBeInTheDocument();

    // A new dialog starts empty, read-only preselected.
    const again = within(await openCreate());
    expect(again.getByLabelText('Username')).toHaveValue('');
    expect(again.getByLabelText('Password')).toHaveValue('');
    expect(again.getByLabelText('Repeat password')).toHaveValue('');
    expect(again.getByLabelText('Role')).toHaveValue('read-only');
  });

  it('submits with Enter from a field', async () => {
    await openPage();
    const dialog = await openCreate();
    await fillCreate(dialog, 'erin', ENTRY);
    await userEvent.keyboard('{Enter}');
    expect(await screen.findByText('User erin created.')).toBeInTheDocument();
    expect(changeRequests()).toHaveLength(1);
  });

  it('reports a duplicate username and keeps everything but the password', async () => {
    await openPage();
    const dialog = await openCreate();
    await fillCreate(dialog, 'bob', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));

    const form = within(dialog);
    // The real answer: `409 slug_conflict`, in the console's own words.
    expect(
      await form.findByText('Creating user bob failed: Username not available'),
    ).toBeInTheDocument();
    expect(form.getByText(USERNAME_TAKEN_MESSAGE)).toBeInTheDocument();
    expect(form.getByText('slug_conflict')).toBeInTheDocument();
    // Not the URL-pair wording of `slug_conflict`, nor the server's text.
    expect(form.getByRole('alert')).not.toHaveTextContent(/link/i);
    expect(form.queryByText('username already exists')).not.toBeInTheDocument();
    expect(form.getByLabelText('Username')).toHaveValue('bob');
    expect(form.getByLabelText('Password')).toHaveValue('');
    expect(form.getByLabelText('Repeat password')).toHaveValue('');
    expect(status()).toHaveTextContent('');
    // A conflict means the list on screen may be out of date (the name can
    // belong to a user created elsewhere): it is read again.
    expect(listRequests()).toHaveLength(2);
  });

  it('explains the name of a disabled user as taken as well', async () => {
    await openPage();
    const dialog = await openCreate();
    // `dave` is disabled: the name is still taken.
    await fillCreate(dialog, 'dave', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));

    const form = within(dialog);
    expect(
      await form.findByText('Creating user dave failed: Username not available'),
    ).toBeInTheDocument();
    expect(form.getByText(/Usernames cannot be reused/)).toBeInTheDocument();
    // Not the URL-pair wording of `slug_conflict`.
    expect(form.getByRole('alert')).not.toHaveTextContent(/link/i);
  });

  it('explains any other conflict answer for a used name the same way', async () => {
    mockConsoleUsers.answerDuplicateWith(409, 'conflict');
    await openPage();
    const dialog = await openCreate();
    await fillCreate(dialog, 'bob', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));
    expect(
      await within(dialog).findByText(
        'Creating user bob failed: Username not available',
      ),
    ).toBeInTheDocument();
  });

  it.each([
    ['username', 'Username not accepted', /lower-case letters/],
    ['password', 'Password not accepted', /12 to 1024 bytes/],
    ['role: not_in_enum', 'Role not accepted', /Admin or Read-only/],
  ])(
    'restates the rule when the server refuses the field %j',
    async (serverMessage, title, rule) => {
      await openPage();
      mockConsoleUsers.refuseNextMutation(400, 'invalid_request', serverMessage);
      const dialog = await openCreate();
      await fillCreate(dialog, 'erin', ENTRY);
      await userEvent.click(confirmButton(dialog, 'Create user'));
      const alert = await within(dialog).findByRole('alert');
      expect(alert).toHaveTextContent(`Creating user erin failed: ${title}`);
      expect(alert).toHaveTextContent(rule);
      expect(within(dialog).getByLabelText('Password')).toHaveValue('');
    },
  );

  it('reports a spent mutation budget with the wait', async () => {
    await openPage();
    mockBackend.rateLimitMutations(1);
    const dialog = await openCreate();
    await fillCreate(dialog, 'erin', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));

    expect(
      await within(dialog).findByText(
        `This session sent too many requests. Try again in ${String(MOCK_MUTATION_RETRY_AFTER_SECONDS)} s.`,
      ),
    ).toBeInTheDocument();
    expect(hasRow('erin')).toBe(false);
    expect(within(dialog).getByLabelText('Password')).toHaveValue('');
  });

  it('reports an unreachable server', async () => {
    await openPage();
    server.use(
      http.post(apiPath('/console-users'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.error();
      }),
    );
    const dialog = await openCreate();
    await fillCreate(dialog, 'erin', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));

    expect(
      await within(dialog).findByText('The server could not be reached.'),
    ).toBeInTheDocument();
    expect(within(dialog).getByLabelText('Password')).toHaveValue('');
    expect(mockConsoleUsers.find('erin')).toBeUndefined();
  });

  it('sends one request for a double click, and nothing shows before the answer', async () => {
    await openPage();
    const release = mockConsoleUsers.holdMutations();
    const dialog = await openCreate();
    await fillCreate(dialog, 'erin', ENTRY);
    await userEvent.dblClick(confirmButton(dialog, 'Create user'));

    await waitFor(() => {
      expect(changeRequests()).toHaveLength(1);
    });
    const busy = confirmButton(dialog, 'Creating…');
    expect(busy).toHaveAttribute('aria-disabled', 'true');
    await userEvent.click(busy);
    await userEvent.click(confirmButton(dialog, 'Cancel'));
    // Still open, still one request, no new row.
    expect(screen.getByRole('dialog')).toBeInTheDocument();
    expect(hasRow('erin')).toBe(false);
    expect(status()).toHaveTextContent('');

    release();
    expect(await screen.findByText('User erin created.')).toBeInTheDocument();
    expect(changeRequests()).toHaveLength(1);
    expect(hasRow('erin')).toBe(true);
  });

  it('cancelling sends nothing and forgets the form', async () => {
    await openPage();
    const dialog = await openCreate();
    await fillCreate(dialog, 'erin', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Cancel'));

    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(changeRequests()).toHaveLength(0);
    expect(document.documentElement.outerHTML).not.toContain(ENTRY);
    expect(within(await openCreate()).getByLabelText('Password')).toHaveValue('');
  });
});

describe('Console users: role change', () => {
  it('names the user and the role; cancelling sends nothing', async () => {
    await openPage();
    const trigger = screen.getByRole('button', {
      name: 'Change role of bob to Admin',
    });
    await userEvent.click(trigger);

    const dialog = screen.getByRole('dialog', {
      name: "Change this user's role?",
    });
    expect(dialog).toHaveAccessibleDescription(/bob/);
    expect(dialog).toHaveAccessibleDescription(/Admin/);
    expect(dialog).not.toHaveAccessibleDescription(/your own account/);
    expect(confirmButton(dialog, 'Cancel')).toHaveFocus();

    await userEvent.click(confirmButton(dialog, 'Cancel'));
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(trigger).toHaveFocus();
    expect(changeRequests()).toHaveLength(0);
  });

  it('sends PATCH {role} once and shows the new role only after the answer', async () => {
    await openPage();
    const release = mockConsoleUsers.holdMutations();
    await userEvent.click(
      screen.getByRole('button', { name: 'Change role of bob to Admin' }),
    );
    const dialog = screen.getByRole('dialog');
    await userEvent.dblClick(confirmButton(dialog, 'Make Admin'));

    await waitFor(() => {
      expect(changeRequests()).toHaveLength(1);
    });
    // In flight: the row still shows what the server last said.
    expect(within(rowOf('bob')).getByText('Read-only')).toBeInTheDocument();
    expect(confirmButton(dialog, 'Changing role…')).toHaveAttribute(
      'aria-disabled',
      'true',
    );

    release();
    expect(await screen.findByText('bob is now Admin.')).toBeInTheDocument();
    expect(within(rowOf('bob')).getByText('Admin')).toBeInTheDocument();
    expect(mockConsoleUsers.mutations).toEqual([
      {
        method: 'PATCH',
        path: '/console-users/bob',
        body: { role: 'admin' },
        status: 200,
      },
    ]);
    expect(changeRequests()).toHaveLength(1);
    expect(listRequests()).toHaveLength(2);
  });

  it('demotes an admin with {role: "read-only"}', async () => {
    await openPage();
    await userEvent.click(
      screen.getByRole('button', { name: 'Change role of carol to Read-only' }),
    );
    await userEvent.click(
      confirmButton(screen.getByRole('dialog'), 'Make Read-only'),
    );
    expect(
      await screen.findByText('carol is now Read-only.'),
    ).toBeInTheDocument();
    expect(mockConsoleUsers.mutations.at(-1)?.body).toEqual({
      role: 'read-only',
    });
  });
});

describe('Console users: disable and enable', () => {
  it('names the user; cancelling sends nothing', async () => {
    await openPage();
    await userEvent.click(screen.getByRole('button', { name: 'Disable bob' }));
    const dialog = screen.getByRole('dialog', { name: 'Disable this user?' });
    expect(dialog).toHaveAccessibleDescription(/bob/);
    expect(dialog).not.toHaveAccessibleDescription(/sign you out/);

    await userEvent.keyboard('{Escape}');
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(changeRequests()).toHaveLength(0);
  });

  it('disables with an empty object, once, and only then shows it', async () => {
    await openPage();
    const release = mockConsoleUsers.holdMutations();
    await userEvent.click(screen.getByRole('button', { name: 'Disable bob' }));
    const dialog = screen.getByRole('dialog');
    await userEvent.dblClick(confirmButton(dialog, 'Disable user'));

    await waitFor(() => {
      expect(changeRequests()).toHaveLength(1);
    });
    expect(within(rowOf('bob')).getByText('Active')).toBeInTheDocument();

    release();
    expect(await screen.findByText('User bob disabled.')).toBeInTheDocument();
    expect(within(rowOf('bob')).getByText('Disabled')).toBeInTheDocument();
    expect(
      screen.getByRole('button', { name: 'Enable bob' }),
    ).toBeInTheDocument();
    expect(mockConsoleUsers.mutations).toEqual([
      {
        method: 'POST',
        path: '/console-users/bob/disable',
        body: {},
        status: 200,
      },
    ]);
  });

  it('enables through the same confirmation', async () => {
    await openPage();
    await userEvent.click(screen.getByRole('button', { name: 'Enable dave' }));
    const dialog = screen.getByRole('dialog', { name: 'Enable this user?' });
    expect(dialog).toHaveAccessibleDescription(/dave/);
    expect(changeRequests()).toHaveLength(0);

    await userEvent.click(confirmButton(dialog, 'Enable user'));
    expect(await screen.findByText('User dave enabled.')).toBeInTheDocument();
    expect(within(rowOf('dave')).getByText('Active')).toBeInTheDocument();
    expect(mockConsoleUsers.mutations).toEqual([
      {
        method: 'POST',
        path: '/console-users/dave/enable',
        body: {},
        status: 200,
      },
    ]);
  });

  it('reports a user that no longer exists and shows the current list', async () => {
    await openPage();
    mockConsoleUsers.seed(
      mockConsoleUsers.users.filter((user) => user.username !== 'bob'),
    );
    await userEvent.click(screen.getByRole('button', { name: 'Disable bob' }));
    const dialog = screen.getByRole('dialog');
    await userEvent.click(confirmButton(dialog, 'Disable user'));

    expect(
      await within(dialog).findByText('Disabling user bob failed: User not found'),
    ).toBeInTheDocument();
    await userEvent.click(confirmButton(dialog, 'Cancel'));
    expect(hasRow('bob')).toBe(false);
  });

  it('reports a spent mutation budget and changes nothing', async () => {
    await openPage();
    mockBackend.rateLimitMutations(1);
    await userEvent.click(screen.getByRole('button', { name: 'Disable bob' }));
    const dialog = screen.getByRole('dialog');
    await userEvent.click(confirmButton(dialog, 'Disable user'));

    expect(
      await within(dialog).findByText(
        `This session sent too many requests. Try again in ${String(MOCK_MUTATION_RETRY_AFTER_SECONDS)} s.`,
      ),
    ).toBeInTheDocument();
    expect(within(rowOf('bob')).getByText('Active')).toBeInTheDocument();
    // Not followed by a list refresh that could hide the refusal.
    expect(listRequests()).toHaveLength(1);
  });
});

describe('Console users: password reset', () => {
  it('names the user; cancelling sends nothing', async () => {
    await openPage();
    await userEvent.click(
      screen.getByRole('button', { name: 'Reset password of bob' }),
    );
    const dialog = screen.getByRole('dialog', {
      name: "Reset this user's password?",
    });
    expect(dialog).toHaveAccessibleDescription(/bob/);
    expect(dialog).toHaveAccessibleDescription(
      /Every session of this user is signed out/,
    );
    expect(dialog).not.toHaveAccessibleDescription(/your own account/);
    const field = within(dialog).getByLabelText('New password');
    expect(field).toHaveFocus();
    expect(field).toHaveAttribute('type', 'password');
    expect(field).toHaveAttribute('autocomplete', 'new-password');

    await userEvent.type(field, ENTRY);
    await userEvent.click(confirmButton(dialog, 'Cancel'));
    expect(changeRequests()).toHaveLength(0);
    expect(document.documentElement.outerHTML).not.toContain(ENTRY);
  });

  it('validates length and confirmation before sending', async () => {
    await openPage();
    await userEvent.click(
      screen.getByRole('button', { name: 'Reset password of bob' }),
    );
    const dialog = screen.getByRole('dialog');
    const form = within(dialog);
    await userEvent.type(form.getByLabelText('New password'), 'é'.repeat(5));
    await userEvent.click(confirmButton(dialog, 'Reset password'));
    expect(form.getByLabelText('New password')).toHaveAccessibleDescription(
      /Too short: 10 bytes/,
    );

    await userEvent.type(form.getByLabelText('New password'), 'é');
    await userEvent.type(form.getByLabelText('Repeat new password'), ENTRY);
    await userEvent.click(confirmButton(dialog, 'Reset password'));
    expect(
      form.getByLabelText('Repeat new password'),
    ).toHaveAccessibleDescription('The two entries are not the same.');
    expect(changeRequests()).toHaveLength(0);
  });

  it('sends POST {password} once and reports it after the answer', async () => {
    await openPage();
    const release = mockConsoleUsers.holdMutations();
    await userEvent.click(
      screen.getByRole('button', { name: 'Reset password of bob' }),
    );
    const dialog = screen.getByRole('dialog');
    const form = within(dialog);
    await userEvent.type(form.getByLabelText('New password'), ENTRY);
    await userEvent.type(form.getByLabelText('Repeat new password'), ENTRY);
    await userEvent.dblClick(confirmButton(dialog, 'Reset password'));

    await waitFor(() => {
      expect(changeRequests()).toHaveLength(1);
    });
    expect(status()).toHaveTextContent('');

    release();
    expect(await screen.findByText('Password of bob reset.')).toBeInTheDocument();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(mockConsoleUsers.mutations).toEqual([
      {
        method: 'POST',
        path: '/console-users/bob/reset-password',
        body: { password: ENTRY },
        status: 200,
      },
    ]);
    // Another user's reset does not touch this session.
    expect(screen.getByRole('table', { name: 'Console users' })).toBeInTheDocument();
  });
});

describe('Console users: actions on the signed-in user', () => {
  it('a self password reset signs out and says why on the login page', async () => {
    const { router } = await openPage();
    await userEvent.click(
      screen.getByRole('button', { name: 'Reset password of alice' }),
    );
    const dialog = screen.getByRole('dialog');
    expect(dialog).toHaveAccessibleDescription(
      /This is your own account: this will sign you out/,
    );
    const form = within(dialog);
    await userEvent.type(form.getByLabelText('New password'), ENTRY);
    await userEvent.type(form.getByLabelText('Repeat new password'), ENTRY);
    await userEvent.click(confirmButton(dialog, 'Reset password'));

    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/login');
    const notice = screen.getByTestId('sign-out-notice');
    expect(notice).toHaveTextContent(
      'Your password was changed. Sign in again with the new password.',
    );
    expect(notice).toHaveAttribute('role', 'status');
    // Not a generic "session ended" text, and the secret is not on screen.
    expect(notice).not.toHaveTextContent(/session/i);
    expect(document.documentElement.outerHTML).not.toContain(ENTRY);
    // The reset, then exactly one refused read.
    expect(mockConsoleUsers.mutations.at(-1)).toMatchObject({
      path: '/console-users/alice/reset-password',
      status: 200,
    });
    expect(listRequests()).toHaveLength(2);

    // Signing in again clears the notice for good.
    await userEvent.type(screen.getByLabelText('Username'), 'alice');
    await userEvent.type(screen.getByLabelText('Password'), MOCK_PASSPHRASE);
    await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));
    await userEvent.click(await screen.findByRole('button', { name: 'Log out' }));
    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    expect(screen.queryByTestId('sign-out-notice')).not.toBeInTheDocument();
  });

  it('disabling oneself is flagged, then signs out with its own message', async () => {
    await openPage();
    await userEvent.click(screen.getByRole('button', { name: 'Disable alice' }));
    const dialog = screen.getByRole('dialog', { name: 'Disable this user?' });
    expect(dialog).toHaveAccessibleDescription(/alice/);
    expect(dialog).toHaveAccessibleDescription(
      /This is your own account: this will sign you out/,
    );
    await userEvent.click(confirmButton(dialog, 'Disable user'));

    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    expect(screen.getByTestId('sign-out-notice')).toHaveTextContent(
      'Your account was disabled, so you have been signed out.',
    );
  });

  it('demoting oneself is flagged, then signs out when the session is revoked', async () => {
    await openPage();
    await userEvent.click(
      screen.getByRole('button', { name: 'Change role of alice to Read-only' }),
    );
    const dialog = screen.getByRole('dialog');
    expect(dialog).toHaveAccessibleDescription(
      /This is your own account: you will lose admin access/,
    );
    await userEvent.click(confirmButton(dialog, 'Make Read-only'));

    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    expect(screen.getByTestId('sign-out-notice')).toHaveTextContent(
      'Your role was changed. Sign in again to continue.',
    );
  });

  it('demoting oneself leads to the not-permitted state when the session is downgraded instead', async () => {
    const client = createQueryClient();
    const { router } = await openPage({ queryClient: client });
    // A server that keeps the session and merely lowers its role.
    server.use(
      http.patch(apiPath('/console-users/:username'), ({ request }) => {
        mockBackend.record(request);
        mockBackend.signIn({ ...READ_ONLY_IDENTITY, username: 'alice' });
        return HttpResponse.json(
          makeConsoleUser(1, { username: 'alice', role: 'read-only' }),
        );
      }),
    );
    await userEvent.click(
      screen.getByRole('button', { name: 'Change role of alice to Read-only' }),
    );
    await userEvent.click(
      confirmButton(screen.getByRole('dialog'), 'Make Read-only'),
    );

    // The refetch is refused (403): no table, no dialog, no admin nav.
    expect(await screen.findByText('Not available')).toBeInTheDocument();
    expect(router.history.location.pathname).toBe('/admin/console-users');
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Console users' }),
    ).not.toBeInTheDocument();
    await waitFor(() => {
      expect(navLabels()).not.toContain('Console Users');
    });
    expect(navLabels()).not.toContain('Audit Log');
    expect(screen.getByTestId('role-badge')).toHaveTextContent('Read-only');
    // Everything read as an admin is gone from the cache.
    // The purge is an effect of the page having unmounted: await it.
    await waitFor(() => {
      expect(
        client
          .getQueryCache()
          .getAll()
          .map((query) => query.queryKey[0]),
      ).toEqual(['auth']);
    });
    // Still signed in: nothing to explain at a login page.
    expect(screen.queryByTestId('sign-out-notice')).not.toBeInTheDocument();
  });
});

describe('Console users: the last active admin', () => {
  function seedSoleAdmin() {
    mockConsoleUsers.seed([
      makeConsoleUser(1, { username: 'alice', role: 'admin' }),
      makeConsoleUser(2, { username: 'bob' }),
      makeConsoleUser(3, {
        username: 'carol',
        role: 'admin',
        status: 'disabled',
      }),
    ]);
  }

  it('disables the controls that would lock the console, with the reason', async () => {
    seedSoleAdmin();
    await openPage();

    const note = 'The only active admin cannot be disabled or demoted.';
    const disable = screen.getByRole('button', { name: 'Disable alice' });
    const demote = screen.getByRole('button', {
      name: 'Change role of alice to Read-only',
    });
    for (const control of [disable, demote]) {
      expect(control).toHaveAttribute('aria-disabled', 'true');
      expect(control).toHaveAccessibleDescription(note);
    }
    expect(within(rowOf('alice')).getByText(note)).toBeInTheDocument();

    await userEvent.click(disable);
    await userEvent.click(demote);
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(changeRequests()).toHaveLength(0);

    // Everything else stays available.
    expect(
      screen.getByRole('button', { name: 'Reset password of alice' }),
    ).toHaveAttribute('aria-disabled', 'false');
    expect(
      screen.getByRole('button', { name: 'Disable bob' }),
    ).toHaveAttribute('aria-disabled', 'false');
    expect(
      screen.getByRole('button', { name: 'Change role of bob to Admin' }),
    ).toHaveAttribute('aria-disabled', 'false');
    // A disabled admin can be demoted: that does not remove an active one.
    expect(
      screen.getByRole('button', { name: 'Change role of carol to Read-only' }),
    ).toHaveAttribute('aria-disabled', 'false');
  });

  it('does not guess when users lie outside the page', async () => {
    mockConsoleUsers.seed([
      makeConsoleUser(0, { username: 'alice', role: 'admin' }),
      ...Array.from({ length: 55 }, (_, index) => makeConsoleUser(index + 1)),
    ]);
    await openPage();
    expect(
      screen.getByRole('button', { name: 'Disable alice' }),
    ).toHaveAttribute('aria-disabled', 'false');
  });

  it('shows the refusal when the server applies the rule', async () => {
    await openPage();
    // Two active admins on screen, so the console offers the action; the
    // server knows better (the other one was just disabled elsewhere).
    mockConsoleUsers.refuseNextMutation(400, 'invalid_request', LAST_ADMIN_MESSAGE);
    await userEvent.click(screen.getByRole('button', { name: 'Disable carol' }));
    const dialog = screen.getByRole('dialog');
    await userEvent.click(confirmButton(dialog, 'Disable user'));

    const form = within(dialog);
    expect(
      await form.findByText('Disabling user carol failed: Invalid request'),
    ).toBeInTheDocument();
    expect(form.getByText(LAST_ADMIN_MESSAGE)).toBeInTheDocument();
    expect(form.getByRole('alert')).toHaveTextContent(LAST_ADMIN_MESSAGE);
    expect(within(rowOf('carol')).getByText('Active')).toBeInTheDocument();
    expect(status()).toHaveTextContent('');
  });

  it('shows the refusal of a demotion as well', async () => {
    await openPage();
    mockConsoleUsers.refuseNextMutation(400, 'invalid_request', LAST_ADMIN_MESSAGE);
    await userEvent.click(
      screen.getByRole('button', { name: 'Change role of carol to Read-only' }),
    );
    const dialog = screen.getByRole('dialog');
    await userEvent.click(confirmButton(dialog, 'Make Read-only'));
    expect(
      await within(dialog).findByText(LAST_ADMIN_MESSAGE),
    ).toBeInTheDocument();
    expect(within(rowOf('carol')).getByText('Admin')).toBeInTheDocument();
  });
});

describe('Console users: permissions', () => {
  it('a read-only user has neither nav item and a deep link sends nothing', async () => {
    renderApp('/admin/console-users', { as: 'read-only' });

    const main = await screen.findByRole('main');
    expect(within(main).getByText('Not available')).toBeInTheDocument();
    expect(
      within(main).getByText(
        'Your role does not include console user management.',
      ),
    ).toBeInTheDocument();
    expect(navLabels()).not.toContain('Console Users');
    expect(navLabels()).not.toContain('Audit Log');
    expect(
      screen.queryByRole('button', { name: 'Create user' }),
    ).not.toBeInTheDocument();
    expect(
      mockBackend.requests.filter((entry) => entry.path.startsWith(USERS)),
    ).toHaveLength(0);
  });

  it('a 403 in mid-session purges the cache and removes the page', async () => {
    const client = createQueryClient();
    await openPage({ queryClient: client });
    // Demoted in another session.
    mockBackend.signIn({ ...READ_ONLY_IDENTITY, username: 'alice' });
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));

    expect(await screen.findByText('Not available')).toBeInTheDocument();
    expect(
      screen.queryByRole('table', { name: 'Console users' }),
    ).not.toBeInTheDocument();
    await waitFor(() => {
      expect(navLabels()).not.toContain('Console Users');
    });
    // The purge is an effect of the page having unmounted: await it.
    await waitFor(() => {
      expect(
        client
          .getQueryCache()
          .getAll()
          .map((query) => query.queryKey[0]),
      ).toEqual(['auth']);
    });
    // One refused read; it is not repeated.
    expect(listRequests()).toHaveLength(2);
  });

  it('a 403 on a change leads to the same state', async () => {
    await openPage();
    mockBackend.signIn({ ...READ_ONLY_IDENTITY, username: 'alice' });
    // The CSRF token changed with the new mock session; keep the old one
    // valid for this request by refusing on the role alone.
    server.use(
      http.post(apiPath('/console-users/:username/disable'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json(
          { error: { code: 'not_authorized', message: 'permission denied' } },
          { status: 403 },
        );
      }),
    );
    await userEvent.click(screen.getByRole('button', { name: 'Disable bob' }));
    await userEvent.click(
      confirmButton(screen.getByRole('dialog'), 'Disable user'),
    );

    expect(await screen.findByText('Not available')).toBeInTheDocument();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
  });

  it('shows "Not permitted" without looping when only this route refuses', async () => {
    server.use(
      http.get(apiPath('/console-users'), ({ request }) => {
        mockBackend.record(request);
        return HttpResponse.json(
          { error: { code: 'not_authorized', message: 'permission denied' } },
          { status: 403 },
        );
      }),
    );
    renderApp('/admin/console-users');

    expect(await screen.findByText('Not permitted')).toBeInTheDocument();
    expect(screen.getByRole('alert')).toHaveTextContent(
      /does not have admin access to console user management/,
    );
    expect(listRequests()).toHaveLength(1);

    await userEvent.click(screen.getByRole('button', { name: 'Check again' }));
    await waitFor(() => {
      expect(listRequests()).toHaveLength(2);
    });
    expect(await screen.findByText('Not permitted')).toBeInTheDocument();
    expect(listRequests()).toHaveLength(2);
  });

  it('a 401 on a change routes to the login page without a special notice', async () => {
    await openPage();
    mockBackend.expireSession();
    await userEvent.click(screen.getByRole('button', { name: 'Disable bob' }));
    await userEvent.click(
      confirmButton(screen.getByRole('dialog'), 'Disable user'),
    );

    expect(
      await screen.findByRole('heading', { name: 'Sign in' }),
    ).toBeInTheDocument();
    expect(screen.queryByTestId('sign-out-notice')).not.toBeInTheDocument();
  });
});

describe('Console users: a password is retained nowhere', () => {
  function spyConsole(): unknown[] {
    const logged: unknown[] = [];
    for (const method of ['log', 'info', 'warn', 'error', 'debug'] as const) {
      vi.spyOn(console, method).mockImplementation((...args: unknown[]) => {
        logged.push(args);
      });
    }
    return logged;
  }

  it('after a failed and after a successful create', async () => {
    const logged = spyConsole();
    const client = createQueryClient();
    const { router } = await openPage({ queryClient: client });
    const scan = (secret: string) => {
      expectSecretNowhere(secret, {
        queryClient: client,
        href: router.history.location.href,
        logged,
      });
    };

    // Refused: the name is taken.
    const dialog = await openCreate();
    await fillCreate(dialog, 'bob', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));
    await within(dialog).findByText(USERNAME_TAKEN_MESSAGE);
    expect(mockConsoleUsers.mutations.at(-1)?.body).toMatchObject({
      password: ENTRY,
    });
    scan(ENTRY);

    // Accepted.
    const form = within(dialog);
    await userEvent.clear(form.getByLabelText('Username'));
    await userEvent.type(form.getByLabelText('Username'), 'erin');
    await userEvent.type(form.getByLabelText('Password'), OTHER_ENTRY);
    await userEvent.type(form.getByLabelText('Repeat password'), OTHER_ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));
    await screen.findByText('User erin created.');
    expect(mockConsoleUsers.mutations.at(-1)).toMatchObject({
      status: 200,
      body: { password: OTHER_ENTRY },
    });
    scan(ENTRY);
    scan(OTHER_ENTRY);
    expect(client.getMutationCache().getAll()).toHaveLength(0);
  });

  it('after a failed and after a successful reset', async () => {
    const logged = spyConsole();
    const client = createQueryClient();
    const { router } = await openPage({ queryClient: client });
    const scan = (secret: string) => {
      expectSecretNowhere(secret, {
        queryClient: client,
        href: router.history.location.href,
        logged,
      });
    };

    await userEvent.click(
      screen.getByRole('button', { name: 'Reset password of bob' }),
    );
    const dialog = screen.getByRole('dialog');
    const form = within(dialog);
    const fill = async (value: string) => {
      await userEvent.type(form.getByLabelText('New password'), value);
      await userEvent.type(form.getByLabelText('Repeat new password'), value);
    };

    // Refused: the mutation budget is spent.
    mockBackend.rateLimitMutations(1);
    await fill(ENTRY);
    await userEvent.click(confirmButton(dialog, 'Reset password'));
    await form.findByText(/Try again in/);
    expect(form.getByLabelText('New password')).toHaveValue('');
    expect(form.getByLabelText('Repeat new password')).toHaveValue('');
    scan(ENTRY);

    // Accepted.
    await fill(OTHER_ENTRY);
    await userEvent.click(confirmButton(dialog, 'Reset password'));
    await screen.findByText('Password of bob reset.');
    expect(mockConsoleUsers.mutations.at(-1)).toMatchObject({
      status: 200,
      body: { password: OTHER_ENTRY },
    });
    scan(ENTRY);
    scan(OTHER_ENTRY);
    expect(client.getMutationCache().getAll()).toHaveLength(0);
  });

  it('even when the server repeats it in an error message', async () => {
    const logged = spyConsole();
    const client = createQueryClient();
    const { router } = await openPage({ queryClient: client });
    mockConsoleUsers.refuseNextMutation(
      400,
      'invalid_request',
      `refused value: ${ENTRY}`,
    );
    const dialog = await openCreate();
    await fillCreate(dialog, 'erin', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));

    expect(
      await within(dialog).findByText('The server refused the request.'),
    ).toBeInTheDocument();
    expectSecretNowhere(ENTRY, {
      queryClient: client,
      href: router.history.location.href,
      logged,
    });
  });

  it('a shown password is hidden again once the request settles', async () => {
    await openPage();
    const dialog = await openCreate();
    await userEvent.click(
      within(dialog).getByRole('button', { name: 'Show passwords' }),
    );
    await fillCreate(dialog, 'bob', ENTRY);
    await userEvent.click(confirmButton(dialog, 'Create user'));
    await within(dialog).findByText(USERNAME_TAKEN_MESSAGE);

    const field = within(dialog).getByLabelText('Password');
    expect(field).toHaveValue('');
    expect(field).toHaveAttribute('type', 'password');
  });
});
