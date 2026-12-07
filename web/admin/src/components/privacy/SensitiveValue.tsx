import { toDisplayText } from '../../model/displayText';
import { StatusBadge } from '../analytics/StatusBadge';
import { cn } from '../ui/cn';
import { CopyButton } from '../ui/UntrustedText';

/** Props of {@link SensitiveValue}. */
export interface SensitiveValueProps {
  /**
   * The value exactly as the server sent it - already masked or coarsened
   * there. `undefined` / `null` / `''` mean the server sent none.
   */
  value: string | null | undefined;
  /** What the value is, e.g. `Coarse network`. Read out before it. */
  label: string;
  /**
   * The value is not measured yet (its source is not being written). Shown
   * as "Not collected yet" - a different statement from "none recorded".
   */
  notCollected?: boolean;
  /** Adds a button that copies the displayed text. Defaults to `false`. */
  copyable?: boolean;
  /** Monospaced digits and letters. Defaults to `true`. */
  mono?: boolean;
  /** Extra classes of the wrapper. */
  className?: string;
}

/**
 * Shows a privacy-sensitive value **exactly as received**.
 *
 * Masking is the server's job and is finished before the value arrives:
 * this component has no second form of the value, no reveal control and no
 * formatting that would suggest more precision than was sent. It never
 * shortens, pads, completes or parses the value. The only change is the
 * one every untrusted string gets (`toDisplayText`): control and invisible
 * bidi characters are made visible, so the text cannot hide or reorder
 * itself. It is always a text node - never a link, never HTML.
 *
 * Three distinct states (`data-state`): `value`, `absent` (an em-dash with
 * "No ... recorded" for assistive technology) and `not-collected`.
 * Copying puts the displayed text on the clipboard, nothing else.
 */
export function SensitiveValue({
  value,
  label,
  notCollected = false,
  copyable = false,
  mono = true,
  className,
}: SensitiveValueProps) {
  if (notCollected) {
    return (
      <span data-state="not-collected" className={className}>
        <span className="sr-only">{label}: </span>
        <StatusBadge>Not collected yet</StatusBadge>
      </span>
    );
  }
  if (value === undefined || value === null || value === '') {
    return (
      <span data-state="absent" className={cn('text-slate-500', className)}>
        <span aria-hidden="true">—</span>
        <span className="sr-only">No {label.toLowerCase()} recorded</span>
      </span>
    );
  }
  const text = toDisplayText(value);
  return (
    <span
      data-state="value"
      className={cn('inline-flex flex-wrap items-center gap-1', className)}
    >
      <span className="sr-only">{label}: </span>
      <span
        data-testid="sensitive-value"
        className={cn('break-all', mono && 'font-mono')}
      >
        {text}
      </span>
      {copyable && <CopyButton value={text} label={`Copy ${label} ${text}`} />}
    </span>
  );
}
