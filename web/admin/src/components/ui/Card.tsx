import type { HTMLAttributes, ReactNode } from 'react';

import { cn } from './cn';

export interface CardProps extends Omit<HTMLAttributes<HTMLElement>, 'title'> {
  /** Optional heading rendered at the top of the card. */
  title?: ReactNode;
  /** Optional content rendered opposite the title (actions, badges). */
  actions?: ReactNode;
}

/** Bordered content surface with an optional title row. */
export function Card({
  title,
  actions,
  className,
  children,
  ...rest
}: CardProps) {
  const hasHeader = title !== undefined || actions !== undefined;
  return (
    <section
      className={cn(
        'rounded-lg border border-slate-200 bg-white shadow-sm',
        className,
      )}
      {...rest}
    >
      {hasHeader && (
        <div className="flex items-center justify-between gap-3 border-b border-slate-200 px-4 py-3">
          {title !== undefined && (
            <h2 className="text-base font-semibold text-slate-900">{title}</h2>
          )}
          {actions}
        </div>
      )}
      <div className="p-4">{children}</div>
    </section>
  );
}
