import {
  useEffect,
  useId,
  useRef,
  type KeyboardEvent,
  type ReactNode,
  type RefObject,
} from 'react';

import { Button } from './Button';
import { Spinner } from './Spinner';

/** Props of {@link ConfirmDialog}. */
export interface ConfirmDialogProps {
  /** Heading; the dialog's accessible name. */
  title: string;
  /** Explanation; the dialog's accessible description. */
  children: ReactNode;
  /** Text of the confirming button. */
  confirmLabel: string;
  /** Text of the confirming button while `pending`. */
  pendingLabel: string;
  /** The action is in flight: both buttons ignore activation. */
  pending: boolean;
  /** Shown under the description, e.g. the failure of the last attempt. */
  error?: ReactNode;
  /** Runs the action. Not called while `pending`. */
  onConfirm: () => void;
  /** Closes without acting (Cancel, Escape). Not called while `pending`. */
  onCancel: () => void;
  /** Element that opened the dialog; focus returns to it on close. */
  returnFocus: HTMLElement | null;
  /** Receives focus on close when `returnFocus` has left the document. */
  fallbackFocus?: RefObject<HTMLElement | null>;
  /**
   * Further content between the description and the error - the fields of
   * a dialog that asks for input. Kept out of the accessible description,
   * which stays the explanation alone.
   */
  extra?: ReactNode;
  /** Style of the confirming button. Defaults to `danger`. */
  confirmVariant?: 'danger' | 'primary';
  /**
   * Receives focus on open instead of Cancel: the first field of a dialog
   * that asks for input.
   */
  initialFocus?: RefObject<HTMLElement | null>;
  /**
   * The confirming button ignores activation although nothing is
   * `pending` (the dialog can still be closed): e.g. a job it started is
   * running. Defaults to `false`.
   */
  confirmDisabled?: boolean;
  /** Text of the dismissing button. Defaults to `Cancel`. */
  cancelLabel?: string;
}

const FOCUSABLE = 'button, [href], input, select, textarea, [tabindex="0"]';

/**
 * Class put on `document.body` while a dialog is open: the page behind
 * does not scroll. A stylesheet class, not an inline style, so the
 * console's CSP (no `style-src 'unsafe-inline'`) is not involved.
 */
export const SCROLL_LOCK_CLASS = 'overflow-hidden';

// Dialogs currently open. The console opens one at a time; the count only
// makes sure the lock is released by the LAST one to close should two ever
// overlap (one opening before the other has unmounted).
let openDialogs = 0;

function lockScroll(): () => void {
  openDialogs += 1;
  if (openDialogs === 1) {
    document.body.classList.add(SCROLL_LOCK_CLASS);
  }
  return () => {
    openDialogs -= 1;
    if (openDialogs === 0) {
      document.body.classList.remove(SCROLL_LOCK_CLASS);
    }
  };
}

/**
 * Makes everything outside `overlay` inert: every sibling of the overlay
 * and of each of its ancestors, up to `document.body`. The dialog stays
 * where React renders it (no portal), so this works wherever it is used.
 *
 * @param overlay The dialog's outermost element.
 * @returns Removes `inert` from exactly the elements this call marked (one
 *   that was inert already stays so).
 */
function makeBackgroundInert(overlay: HTMLElement): () => void {
  const marked: Element[] = [];
  let node: Element = overlay;
  while (node !== document.body && node.parentElement !== null) {
    for (const sibling of node.parentElement.children) {
      if (sibling !== node && !sibling.hasAttribute('inert')) {
        sibling.setAttribute('inert', '');
        marked.push(sibling);
      }
    }
    node = node.parentElement;
  }
  return () => {
    for (const element of marked) {
      element.removeAttribute('inert');
    }
  };
}

/**
 * Modal confirmation for a consequential action.
 *
 * Built from plain elements (no dialog library, and not `<dialog>`, whose
 * modal mode jsdom does not implement): `role="dialog"`, `aria-modal`,
 * labelled by its heading and described by its body. On open, focus moves
 * to Cancel - the safe choice; Tab and Shift+Tab stay inside; Escape
 * cancels; on close, focus returns to the control that opened it. While
 * the action is pending the dialog cannot be dismissed and its buttons
 * stay focusable but inert, so focus is never dropped.
 *
 * While it is open:
 *  - the page behind does not scroll: `document.body` carries
 *    {@link SCROLL_LOCK_CLASS} (the document is the console's scroller);
 *  - the page behind is `inert` - not focusable, not clickable and absent
 *    from the accessibility tree. The HTML `inert` attribute is used
 *    rather than `aria-hidden` bookkeeping: every browser the console
 *    supports implements it (Chrome 102, Firefox 112, Safari 15.5), and it
 *    covers pointer, keyboard and assistive technology at once. jsdom
 *    reflects the attribute but does not act on it, so the Tab handling
 *    below remains the guarantee there - and for content React adds
 *    behind the dialog after it opened (a refreshed list), which is not
 *    re-marked;
 *  - a click on the backdrop does NOT dismiss: the dialog guards a
 *    consequential action, and only Cancel or Escape close it. The click
 *    does not take focus out of the dialog either.
 *
 * Both are undone on close and on unmount (before focus returns to the
 * opener, which is inert until then).
 */
export function ConfirmDialog({
  title,
  children,
  confirmLabel,
  pendingLabel,
  pending,
  error,
  onConfirm,
  onCancel,
  returnFocus,
  fallbackFocus,
  extra,
  confirmVariant = 'danger',
  initialFocus,
  confirmDisabled = false,
  cancelLabel = 'Cancel',
}: ConfirmDialogProps) {
  const titleId = useId();
  const bodyId = useId();
  const overlayRef = useRef<HTMLDivElement>(null);
  const panelRef = useRef<HTMLDivElement>(null);
  const cancelRef = useRef<HTMLButtonElement>(null);

  useEffect(() => {
    const unlockScroll = lockScroll();
    const restoreBackground =
      overlayRef.current === null
        ? () => undefined
        : makeBackgroundInert(overlayRef.current);
    // The node at open time is the one wanted.
    (initialFocus?.current ?? cancelRef.current)?.focus();
    return () => {
      // First: an inert opener cannot take focus.
      restoreBackground();
      unlockScroll();
      if (returnFocus?.isConnected === true) {
        returnFocus.focus();
      } else {
        // The node at close time is the one wanted.
        // eslint-disable-next-line react-hooks/exhaustive-deps
        fallbackFocus?.current?.focus();
      }
    };
    // Captured once: the opener of this dialog instance.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  const handleKeyDown = (event: KeyboardEvent<HTMLDivElement>) => {
    if (event.key === 'Escape') {
      event.stopPropagation();
      if (!pending) {
        onCancel();
      }
      return;
    }
    if (event.key !== 'Tab' || panelRef.current === null) {
      return;
    }
    const focusable = Array.from(
      panelRef.current.querySelectorAll<HTMLElement>(FOCUSABLE),
    );
    const first = focusable[0];
    const last = focusable[focusable.length - 1];
    if (first === undefined || last === undefined) {
      return;
    }
    const active = document.activeElement;
    if (event.shiftKey && (active === first || !panelRef.current.contains(active))) {
      event.preventDefault();
      last.focus();
    } else if (!event.shiftKey && active === last) {
      event.preventDefault();
      first.focus();
    }
  };

  return (
    <div
      ref={overlayRef}
      data-testid="dialog-backdrop"
      // Pressing on the backdrop must not move focus out of the dialog.
      onMouseDown={(event) => {
        if (event.target === event.currentTarget) {
          event.preventDefault();
        }
      }}
      className="fixed inset-0 z-50 flex items-center justify-center bg-slate-900/50 p-4"
    >
      <div
        ref={panelRef}
        role="dialog"
        aria-modal="true"
        aria-labelledby={titleId}
        aria-describedby={bodyId}
        onKeyDown={handleKeyDown}
        className="flex w-full max-w-md flex-col gap-3 rounded-lg bg-white p-5 shadow-xl"
      >
        <h2 id={titleId} className="text-lg font-semibold text-slate-900">
          {title}
        </h2>
        <div id={bodyId} className="text-sm text-slate-700">
          {children}
        </div>
        {extra}
        {error}
        <div className="mt-2 flex items-center justify-end gap-2">
          {pending && <Spinner label={pendingLabel} />}
          <Button
            ref={cancelRef}
            variant="secondary"
            aria-disabled={pending}
            onClick={() => {
              if (!pending) {
                onCancel();
              }
            }}
          >
            {cancelLabel}
          </Button>
          <Button
            variant={confirmVariant}
            aria-disabled={pending || confirmDisabled}
            onClick={() => {
              if (!pending && !confirmDisabled) {
                onConfirm();
              }
            }}
          >
            {pending ? pendingLabel : confirmLabel}
          </Button>
        </div>
      </div>
    </div>
  );
}
