import type { ReactNode } from 'react';

import { cn } from '../ui/cn';

/** Meaning of a {@link StatusBadge}; each tone has a fixed colour pair. */
export type StatusTone = 'neutral' | 'info' | 'success' | 'warning' | 'danger';

const TONE_CLASS: Readonly<Record<StatusTone, string>> = {
  neutral: 'bg-slate-200 text-slate-800',
  info: 'bg-sky-100 text-sky-900',
  success: 'bg-emerald-100 text-emerald-900',
  warning: 'bg-amber-100 text-amber-900',
  danger: 'bg-red-100 text-red-900',
};

/** Props of {@link StatusBadge}. */
export interface StatusBadgeProps {
  /** Meaning; picks the colours. Defaults to `neutral`. */
  tone?: StatusTone;
  /** The status in words. The colour never carries it alone. */
  children: ReactNode;
  /** Extra classes. */
  className?: string;
}

/** Small pill naming a state ("Not collected yet", "Earlier data", ...). */
export function StatusBadge({
  tone = 'neutral',
  children,
  className,
}: StatusBadgeProps) {
  return (
    <span
      data-tone={tone}
      className={cn(
        'inline-flex items-center rounded-full px-2 py-0.5 text-xs font-semibold whitespace-nowrap',
        TONE_CLASS[tone],
        className,
      )}
    >
      {children}
    </span>
  );
}
