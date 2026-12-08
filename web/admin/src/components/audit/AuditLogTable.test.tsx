import { screen, within } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';

import { auditLogEntrySchema } from '../../api/auditLogSchemas';
import type { AuditLogEntry } from '../../model/auditLog';
import { findHashLeaks } from '../../test/leakScan';
import { renderInRouter } from '../../test/renderInRouter';
import { AuditLogTable } from './AuditLogTable';

/**
 * `AuditLogTable` on rows shaped exactly like the ones the real listener
 * returns (Task 07.0/05; the same shapes are pinned on the binary by
 * `e2e/contract.spec.ts`): transport rows with a recorded peer, command
 * rows with argument NAMES, a refused anonymous request without a name.
 * Threat model T-193 (presence-only source) and T-197 (untrusted text).
 */

const NOW = Math.floor(Date.UTC(2026, 11, 3, 12, 0, 0) / 1000);
const XSS = '<img src=x onerror=alert(1)>';
/** A right-to-left override and a zero-width space inside a name. */
const HIDDEN = 'ad‮nim​';
/** Opaque target id of a `user.*` row: 32 hex digits, not a digest. */
const TARGET = '893a1621ee5e3d0367c7a6f141de3c59';

const ROWS: AuditLogEntry[] = [
  {
    occurred_at: NOW,
    console_user: XSS,
    transport: 'admin',
    action: 'login.failure',
    target_type: 'session',
    result: 'failure',
    fields: [],
    source_present: true,
  },
  {
    occurred_at: NOW - 1,
    console_user: 'alice',
    transport: 'admin',
    action: 'user.create',
    target_id: TARGET,
    result: 'ok',
    fields: ['password', 'role'],
    source_present: false,
  },
  {
    occurred_at: NOW - 2,
    console_user: '',
    transport: 'admin',
    action: 'permission_denied',
    target_type: 'session',
    result: 'csrf_failed',
    fields: [],
    source_present: true,
  },
  {
    occurred_at: NOW - 3,
    console_user: HIDDEN,
    transport: 'admin',
    action: 'login.failure',
    target_type: 'session',
    result: 'failure',
    fields: [],
    source_present: true,
  },
  {
    occurred_at: NOW - 4,
    console_user: 'alice',
    transport: 'cli',
    action: 'admin.create_first_admin',
    target_type: 'user',
    target_id: 'alice',
    result: 'success',
    fields: [],
    source_present: false,
  },
  {
    occurred_at: NOW - 5,
    console_user: 'bob',
    transport: 'admin',
    action: 'user.set_role',
    result: 'not_authorized',
    fields: ['role', XSS],
    source_present: false,
  },
];

async function mount(rows: readonly AuditLogEntry[] = ROWS) {
  const pagination = {
    pageRequest: { page: 1, page_size: 50 },
    setPage: vi.fn(),
    setPageSize: vi.fn(),
    toggleSort: vi.fn(),
  };
  function Table() {
    return (
      <AuditLogTable
        data={{
          items: [...rows],
          total: rows.length,
          page: 1,
          page_size: 50,
        }}
        error={null}
        isFetching={false}
        onRetry={vi.fn()}
        pagination={pagination}
        filtered={false}
      />
    );
  }
  await renderInRouter(Table);
  const table = await screen.findByRole('table', { name: 'Audit log' });
  return { table, pagination };
}

function bodyRows(table: HTMLElement): HTMLElement[] {
  return within(table).getAllByRole('row').slice(1);
}

function cell(row: HTMLElement, table: HTMLElement, header: string): HTMLElement {
  const headers = within(table)
    .getAllByRole('columnheader')
    .map((item) => item.textContent.trim());
  const index = headers.indexOf(header);
  const found = within(row).getAllByRole('cell')[index];
  if (index < 0 || found === undefined) {
    throw new Error(`no column ${header}`);
  }
  return found;
}

describe('AuditLogTable: real-shaped rows', () => {
  it('the fixtures are rows the strict schema accepts and hold no digest', () => {
    for (const row of ROWS) {
      expect(auditLogEntrySchema.safeParse(row).success).toBe(true);
    }
    expect(findHashLeaks(ROWS)).toEqual([]);
  });

  it('keeps the server order and offers no sort', async () => {
    const { table } = await mount();
    expect(
      bodyRows(table).map((row) => cell(row, table, 'Action').textContent),
    ).toEqual(ROWS.map((row) => row.action));
    expect(
      within(table).queryByRole('button', { name: /sort/i }),
    ).not.toBeInTheDocument();
    for (const header of within(table).getAllByRole('columnheader')) {
      expect(header).not.toHaveAttribute('aria-sort');
    }
  });
});

describe('AuditLogTable: untrusted text (T-197)', () => {
  it('renders a hostile failed-login name as inert text, marked unverified', async () => {
    const { table } = await mount();
    const row = bodyRows(table)[0] as HTMLElement;
    const user = cell(row, table, 'Console User');
    expect(user).toHaveTextContent(XSS);
    expect(user).toHaveTextContent('Unverified name');
    // Text only: nothing in the table became an element of its own.
    expect(table.querySelector('img, script, iframe, a[href]')).toBeNull();
    expect(table.innerHTML).not.toContain('<img');
    expect(table.innerHTML).toContain('&lt;img src=x onerror=alert(1)&gt;');
  });

  it('makes hidden and bidi characters of a name visible', async () => {
    const { table } = await mount();
    const user = cell(bodyRows(table)[3] as HTMLElement, table, 'Console User');
    expect(user.textContent).toContain('<U+202E>');
    expect(user.textContent).toContain('<U+200B>');
    expect(user.textContent).not.toContain('‮');
    expect(user.textContent).not.toContain('​');
    // The tooltip carries the same visible form.
    for (const titled of user.querySelectorAll('[title]')) {
      expect(titled.getAttribute('title')).not.toContain('‮');
    }
  });

  it('does not mark an authenticated actor as unverified', async () => {
    const { table } = await mount();
    for (const index of [1, 4, 5]) {
      expect(
        cell(bodyRows(table)[index] as HTMLElement, table, 'Console User'),
      ).not.toHaveTextContent('Unverified name');
    }
  });

  it('shows a row without a name as "none recorded", not as an empty cell', async () => {
    const { table } = await mount();
    const user = cell(bodyRows(table)[2] as HTMLElement, table, 'Console User');
    expect(user).toHaveTextContent('—');
    expect(
      within(user).getByText('No console user recorded'),
    ).toBeInTheDocument();
    expect(user).not.toHaveTextContent('Unverified name');
  });

  it('lists field NAMES as text - a hostile one included - and never a value', async () => {
    const { table } = await mount();
    const created = cell(bodyRows(table)[1] as HTMLElement, table, 'Fields');
    expect(
      within(within(created).getByRole('list', { name: 'Field names' }))
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual(['password', 'role']);
    const refused = cell(bodyRows(table)[5] as HTMLElement, table, 'Fields');
    expect(
      within(refused)
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual(['role', XSS]);
    expect(refused.querySelector('img')).toBeNull();
    // A transport row has no field: an em-dash, not an empty list.
    const login = cell(bodyRows(table)[0] as HTMLElement, table, 'Fields');
    expect(within(login).queryByRole('list')).not.toBeInTheDocument();
    expect(within(login).getByText('No fields')).toBeInTheDocument();
  });
});

describe('AuditLogTable: source presence only (T-193)', () => {
  it('states that a peer was recorded, or an em-dash - never an address or a hash', async () => {
    const { table } = await mount();
    const rows = bodyRows(table);
    ROWS.forEach((entry, index) => {
      const source = cell(rows[index] as HTMLElement, table, 'Source');
      if (entry.source_present) {
        expect(source).toHaveTextContent('Network peer recorded');
      } else {
        expect(within(source).getByText('No network peer recorded')).toBeInTheDocument();
        expect(source).not.toHaveTextContent('Network peer recorded');
      }
    });
    const html = table.outerHTML;
    expect(html).not.toMatch(/[0-9a-fA-F]{64}/);
    expect(html).not.toMatch(/_hash/i);
    expect(html).not.toMatch(/\b\d{1,3}(\.\d{1,3}){3}\b/);
  });

  it('shows absent optional members as em-dashes, never as "null" or "undefined"', async () => {
    const { table } = await mount();
    const created = bodyRows(table)[1] as HTMLElement;
    expect(
      within(cell(created, table, 'Target Type')).getByText('No target type'),
    ).toBeInTheDocument();
    expect(cell(created, table, 'Target ID')).toHaveTextContent(TARGET);
    const login = bodyRows(table)[0] as HTMLElement;
    expect(cell(login, table, 'Target Type')).toHaveTextContent('session');
    expect(
      within(cell(login, table, 'Target ID')).getByText('No target ID'),
    ).toBeInTheDocument();
    expect(
      within(cell(login, table, 'Request ID')).getByText('No request ID'),
    ).toBeInTheDocument();
    expect(table).not.toHaveTextContent(/\bnull\b|\bundefined\b/);
  });
});
