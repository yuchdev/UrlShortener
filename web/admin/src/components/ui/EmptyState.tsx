import type { ReactNode } from 'react';

export interface EmptyStateProps {
  /** Short headline, e.g. "No results". */
  title: string;
  /** Optional explanatory text. */
  description?: string;
  /** Optional call to action (e.g. a Button). */
  action?: ReactNode;
}

/** Placeholder shown when a view has nothing to display. */
export function EmptyState({ title, description, action }: EmptyStateProps) {
  return (
    <div className="flex flex-col items-center gap-2 rounded-lg border border-dashed border-slate-300 bg-white px-6 py-10 text-center">
      <p className="text-base font-semibold text-slate-800">{title}</p>
      {description !== undefined && (
        <p className="max-w-prose text-sm text-slate-500">{description}</p>
      )}
      {action !== undefined && <div className="mt-2">{action}</div>}
    </div>
  );
}
