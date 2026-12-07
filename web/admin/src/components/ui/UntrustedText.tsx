import { useState } from 'react';

import { toDisplayText } from '../../model/displayText';
import { Button } from './Button';
import { cn } from './cn';

/** Props of {@link UntrustedText}. */
export interface UntrustedTextProps {
  /** The value exactly as the server sent it. */
  value: string;
  /** Cuts long text with an ellipsis. Defaults to `true`. */
  truncate?: boolean;
  /** Extra classes (e.g. `font-mono`, a width). */
  className?: string;
}

/**
 * Renders an attacker- or user-controlled string (target URL, referrer,
 * user agent, domain, tag, metadata or campaign value).
 *
 * Always a text node: never a link, never HTML. Control and invisible
 * bidi characters are shown as `<U+XXXX>` (`toDisplayText`), and the same
 * visible form goes to the `title`, so neither the cell nor its tooltip
 * can be reordered or hidden. Use {@link CopyButton} for the raw value.
 */
export function UntrustedText({
  value,
  truncate = true,
  className,
}: UntrustedTextProps) {
  const text = toDisplayText(value);
  return (
    <span
      title={text}
      className={cn(truncate ? 'block max-w-xs truncate' : 'break-all', className)}
    >
      {text}
    </span>
  );
}

/** Props of {@link CopyButton}. */
export interface CopyButtonProps {
  /** The exact raw value to put on the clipboard. */
  value: string;
  /** Button text and accessible name, e.g. `Copy target URL`. */
  label: string;
}

/**
 * Copies a value to the clipboard exactly as the server sent it (hidden
 * characters included: what is copied is the data, not its display form).
 * Confirms with "Copied", also announced to assistive technology.
 */
export function CopyButton({ value, label }: CopyButtonProps) {
  const [copied, setCopied] = useState(false);
  return (
    <>
      <Button
        variant="ghost"
        size="sm"
        aria-label={label}
        onClick={() => {
          void (async () => {
            try {
              await navigator.clipboard.writeText(value);
              setCopied(true);
            } catch {
              setCopied(false);
            }
          })();
        }}
      >
        {copied ? 'Copied' : 'Copy'}
      </Button>
      <span className="sr-only" aria-live="polite">
        {copied ? `${label}: copied` : ''}
      </span>
    </>
  );
}
