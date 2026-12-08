import { render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { useState } from 'react';
import { describe, expect, it, vi } from 'vitest';

import { ConfirmDialog, SCROLL_LOCK_CLASS } from './ConfirmDialog';

interface PageProps {
  pending?: boolean;
  onConfirm?: () => void;
  onCancel?: () => void;
}

/**
 * A page shaped like the console: a header and a sidebar beside the main
 * area, and inside the main area a list with the opener, a link after it,
 * and - once opened - the dialog, rendered deep in the tree.
 */
function Page({ pending = false, onConfirm, onCancel }: PageProps) {
  const [opener, setOpener] = useState<HTMLElement | null>(null);
  return (
    <div data-testid="app">
      <header data-testid="header">
        <a href="#top">Skip to content</a>
      </header>
      <nav data-testid="sidebar">
        <a href="#links">Links</a>
      </nav>
      <main data-testid="main">
        <section data-testid="list">
          <button
            type="button"
            onClick={(event) => {
              setOpener(event.currentTarget);
            }}
          >
            Open
          </button>
          <a href="#after">After</a>
        </section>
        <div data-testid="dialog-host">
          {opener !== null && (
            <ConfirmDialog
              title="Proceed?"
              confirmLabel="Proceed"
              pendingLabel="Working…"
              pending={pending}
              onConfirm={() => onConfirm?.()}
              onCancel={() => {
                onCancel?.();
                setOpener(null);
              }}
              returnFocus={opener}
            >
              <p>This cannot be undone here.</p>
            </ConfirmDialog>
          )}
        </div>
      </main>
    </div>
  );
}

async function openDialog(props: PageProps = {}) {
  const user = userEvent.setup();
  const view = render(<Page {...props} />);
  const opener = screen.getByRole('button', { name: 'Open' });
  await user.click(opener);
  const dialog = screen.getByRole('dialog', { name: 'Proceed?' });
  return {
    user,
    view,
    opener,
    dialog,
    cancel: within(dialog).getByRole('button', { name: 'Cancel' }),
    backdrop: screen.getByTestId('dialog-backdrop'),
  };
}

const BACKGROUND = ['header', 'sidebar', 'list'] as const;

function inertIds(): string[] {
  return Array.from(document.querySelectorAll('[inert]'), (element) =>
    element.getAttribute('data-testid') ?? element.tagName,
  ).sort();
}

describe('ConfirmDialog: scroll lock', () => {
  it('locks the scrolling of the body while open and releases it on close', async () => {
    const { user, cancel } = await openDialog();
    expect(document.body).toHaveClass(SCROLL_LOCK_CLASS);
    // A class from the stylesheet: no inline style is written (CSP).
    expect(document.body.getAttribute('style')).toBeNull();
    expect(document.documentElement.getAttribute('style')).toBeNull();

    await user.click(cancel);
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(document.body).not.toHaveClass(SCROLL_LOCK_CLASS);
  });

  it('is not locked before the dialog opens', () => {
    render(<Page />);
    expect(document.body).not.toHaveClass(SCROLL_LOCK_CLASS);
    expect(inertIds()).toEqual([]);
  });

  it('releases the lock and the background when unmounted while open', async () => {
    const { view } = await openDialog();
    expect(document.body).toHaveClass(SCROLL_LOCK_CLASS);
    expect(inertIds()).not.toEqual([]);

    // E.g. a route change while the dialog is up.
    view.unmount();
    expect(document.body).not.toHaveClass(SCROLL_LOCK_CLASS);
    expect(inertIds()).toEqual([]);
  });

  it('keeps the lock until the last of two overlapping dialogs has closed', () => {
    const dialog = (title: string) => (
      <ConfirmDialog
        title={title}
        confirmLabel="Proceed"
        pendingLabel="Working…"
        pending={false}
        onConfirm={() => undefined}
        onCancel={() => undefined}
        returnFocus={null}
      >
        <p>Body</p>
      </ConfirmDialog>
    );
    const first = render(dialog('First'));
    const second = render(dialog('Second'));
    expect(document.body).toHaveClass(SCROLL_LOCK_CLASS);

    first.unmount();
    expect(document.body).toHaveClass(SCROLL_LOCK_CLASS);
    second.unmount();
    expect(document.body).not.toHaveClass(SCROLL_LOCK_CLASS);
    expect(inertIds()).toEqual([]);

    // The count is back to zero: the next dialog locks and unlocks again.
    const third = render(dialog('Third'));
    expect(document.body).toHaveClass(SCROLL_LOCK_CLASS);
    third.unmount();
    expect(document.body).not.toHaveClass(SCROLL_LOCK_CLASS);
  });
});

describe('ConfirmDialog: background', () => {
  it('marks everything outside the dialog inert while open, and nothing of the dialog', async () => {
    const { user, dialog, cancel, backdrop } = await openDialog();
    for (const id of BACKGROUND) {
      expect(screen.getByTestId(id)).toHaveAttribute('inert');
    }
    expect(inertIds()).toEqual([...BACKGROUND].sort());
    // Neither the dialog nor an ancestor of it: that would disable it.
    expect(dialog.closest('[inert]')).toBeNull();
    expect(backdrop.closest('[inert]')).toBeNull();
    // Every focusable element outside the dialog is inside an inert one.
    for (const element of document.querySelectorAll<HTMLElement>(
      'a, button',
    )) {
      expect(
        dialog.contains(element) || element.closest('[inert]') !== null,
      ).toBe(true);
    }

    await user.click(cancel);
    expect(inertIds()).toEqual([]);
  });

  it('leaves an element that was inert before as it was', async () => {
    const user = userEvent.setup();
    render(<Page />);
    screen.getByTestId('sidebar').setAttribute('inert', '');
    await user.click(screen.getByRole('button', { name: 'Open' }));
    expect(inertIds()).toEqual([...BACKGROUND].sort());

    await user.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(inertIds()).toEqual(['sidebar']);
  });

  it('returns focus to the opener on close, after the background is live again', async () => {
    const { user, opener, cancel } = await openDialog();
    expect(opener.closest('[inert]')).not.toBeNull();
    await user.click(cancel);
    expect(opener.closest('[inert]')).toBeNull();
    expect(opener).toHaveFocus();
  });
});

describe('ConfirmDialog: keyboard and backdrop', () => {
  it('keeps focus inside through Tab and Shift+Tab, in both directions', async () => {
    const { user, dialog, cancel } = await openDialog();
    const confirm = within(dialog).getByRole('button', { name: 'Proceed' });
    expect(cancel).toHaveFocus();

    // Forwards, past the last control and round again.
    for (const expected of [confirm, cancel, confirm, cancel]) {
      await user.tab();
      expect(expected).toHaveFocus();
      expect(dialog).toContainElement(document.activeElement as HTMLElement);
    }
    // Backwards, past the first control and round again.
    for (const expected of [confirm, cancel, confirm, cancel]) {
      await user.tab({ shift: true });
      expect(expected).toHaveFocus();
      expect(dialog).toContainElement(document.activeElement as HTMLElement);
    }
  });

  it('keeps focus inside while pending, when neither button acts', async () => {
    const { user, dialog } = await openDialog({ pending: true });
    for (let press = 0; press < 5; press += 1) {
      await user.tab({ shift: press % 2 === 1 });
      expect(dialog).toContainElement(document.activeElement as HTMLElement);
    }
  });

  it('cancels on Escape, once, without confirming', async () => {
    const onConfirm = vi.fn<() => void>();
    const onCancel = vi.fn<() => void>();
    const { user, opener } = await openDialog({ onConfirm, onCancel });
    await user.keyboard('{Escape}');
    expect(onCancel).toHaveBeenCalledTimes(1);
    expect(onConfirm).not.toHaveBeenCalled();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(opener).toHaveFocus();
  });

  it('ignores Escape while pending', async () => {
    const onCancel = vi.fn<() => void>();
    const { user } = await openDialog({ pending: true, onCancel });
    await user.keyboard('{Escape}');
    expect(onCancel).not.toHaveBeenCalled();
    expect(screen.getByRole('dialog')).toBeInTheDocument();
    expect(document.body).toHaveClass(SCROLL_LOCK_CLASS);
  });

  it('does not dismiss on a backdrop click and keeps focus in the dialog', async () => {
    const onConfirm = vi.fn<() => void>();
    const onCancel = vi.fn<() => void>();
    const { user, dialog, cancel, backdrop } = await openDialog({
      onConfirm,
      onCancel,
    });
    await user.click(backdrop);
    await user.dblClick(backdrop);
    expect(onCancel).not.toHaveBeenCalled();
    expect(onConfirm).not.toHaveBeenCalled();
    expect(dialog).toBeInTheDocument();
    expect(cancel).toHaveFocus();
    expect(document.body).toHaveClass(SCROLL_LOCK_CLASS);

    // Still closable the intended way afterwards.
    await user.keyboard('{Escape}');
    expect(onCancel).toHaveBeenCalledTimes(1);
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
  });
});
