import { render, screen, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { useState } from 'react';
import { describe, expect, it, vi } from 'vitest';

import { DisableUrlPairDialog } from './DisableUrlPairDialog';

interface HarnessProps {
  pending?: boolean;
  error?: string;
  onConfirm?: () => void;
  onCancel?: () => void;
}

/** A page with the opener button and, once opened, the dialog. */
function Harness({
  pending = false,
  error,
  onConfirm = () => undefined,
  onCancel,
}: HarnessProps) {
  const [opener, setOpener] = useState<HTMLElement | null>(null);
  return (
    <>
      <button
        type="button"
        onClick={(event) => {
          setOpener(event.currentTarget);
        }}
      >
        Disable promo-2026
      </button>
      {opener !== null && (
        <DisableUrlPairDialog
          slug="promo-2026"
          pending={pending}
          error={error === undefined ? undefined : <p role="alert">{error}</p>}
          onConfirm={onConfirm}
          onCancel={() => {
            onCancel?.();
            setOpener(null);
          }}
          returnFocus={opener}
        />
      )}
    </>
  );
}

async function open(props: HarnessProps = {}) {
  const user = userEvent.setup();
  const view = render(<Harness {...props} />);
  const opener = screen.getByRole('button', { name: 'Disable promo-2026' });
  await user.click(opener);
  const dialog = screen.getByRole('dialog', { name: 'Disable this link?' });
  return { user, view, opener, dialog };
}

describe('DisableUrlPairDialog', () => {
  it('names the slug being disabled and says what happens', async () => {
    const { dialog } = await open();
    expect(dialog).toHaveAttribute('aria-modal', 'true');
    expect(dialog).toHaveAccessibleDescription(
      'The short link promo-2026 will stop redirecting until it is enabled again. Nothing is deleted.',
    );
    expect(within(dialog).getByText('promo-2026')).toBeVisible();
    // The server records a console change as a `link.update` with the
    // NAMES of the fields that changed, nothing more: the dialog promises
    // no audit entry, no log and no history of the action.
    expect(dialog.textContent).not.toMatch(
      /audit|logged|recorded|history|tracked/i,
    );
  });

  it('starts on Cancel and sends nothing until confirmed', async () => {
    const onConfirm = vi.fn<() => void>();
    const onCancel = vi.fn<() => void>();
    const { user, dialog, opener } = await open({ onConfirm, onCancel });
    expect(
      within(dialog).getByRole('button', { name: 'Cancel' }),
    ).toHaveFocus();
    expect(onConfirm).not.toHaveBeenCalled();

    await user.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(onCancel).toHaveBeenCalledTimes(1);
    expect(onConfirm).not.toHaveBeenCalled();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(opener).toHaveFocus();
  });

  it('confirms once per activation', async () => {
    const onConfirm = vi.fn<() => void>();
    const { user, dialog } = await open({ onConfirm });
    await user.click(
      within(dialog).getByRole('button', { name: 'Disable link' }),
    );
    expect(onConfirm).toHaveBeenCalledTimes(1);
  });

  it('is operable by keyboard: Tab stays inside, Escape cancels, focus returns', async () => {
    const onConfirm = vi.fn<() => void>();
    const onCancel = vi.fn<() => void>();
    const { user, dialog, opener } = await open({ onConfirm, onCancel });
    const cancel = within(dialog).getByRole('button', { name: 'Cancel' });
    const confirm = within(dialog).getByRole('button', {
      name: 'Disable link',
    });

    expect(cancel).toHaveFocus();
    await user.tab();
    expect(confirm).toHaveFocus();
    await user.tab();
    expect(cancel).toHaveFocus();
    await user.tab({ shift: true });
    expect(confirm).toHaveFocus();

    await user.keyboard('{Escape}');
    expect(onCancel).toHaveBeenCalledTimes(1);
    expect(onConfirm).not.toHaveBeenCalled();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    expect(opener).toHaveFocus();
  });

  it('cannot be submitted twice or dismissed while the request is in flight', async () => {
    const onConfirm = vi.fn<() => void>();
    const onCancel = vi.fn<() => void>();
    const { user, dialog } = await open({ pending: true, onConfirm, onCancel });
    const confirm = within(dialog).getByRole('button', { name: 'Disabling…' });
    const cancel = within(dialog).getByRole('button', { name: 'Cancel' });
    expect(confirm).toHaveAttribute('aria-disabled', 'true');
    expect(cancel).toHaveAttribute('aria-disabled', 'true');
    expect(within(dialog).getByRole('status')).toHaveTextContent('Disabling…');

    await user.click(confirm);
    await user.dblClick(confirm);
    await user.click(cancel);
    await user.keyboard('{Escape}');
    expect(onConfirm).not.toHaveBeenCalled();
    expect(onCancel).not.toHaveBeenCalled();
    expect(screen.getByRole('dialog')).toBeInTheDocument();
    // The buttons stay focusable, so focus is never dropped.
    confirm.focus();
    expect(confirm).toHaveFocus();
  });

  it('stays open and shows the refusal of the last attempt', async () => {
    const { dialog } = await open({
      error: 'Disabling link promo-2026 failed',
    });
    expect(within(dialog).getByRole('alert')).toHaveTextContent(
      'Disabling link promo-2026 failed',
    );
    expect(
      within(dialog).getByRole('button', { name: 'Disable link' }),
    ).toHaveAttribute('aria-disabled', 'false');
  });
});
