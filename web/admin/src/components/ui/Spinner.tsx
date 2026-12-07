import { cn } from './cn';

export interface SpinnerProps {
  /** Accessible status text. Defaults to "Loading". */
  label?: string;
  /** Extra classes (e.g. size overrides such as `h-8 w-8`). */
  className?: string;
}

/** Indeterminate loading indicator (pure CSS animation). */
export function Spinner({ label = 'Loading', className }: SpinnerProps) {
  return (
    <span role="status" className="inline-flex items-center">
      <span
        aria-hidden="true"
        className={cn(
          'inline-block h-5 w-5 animate-spin rounded-full border-2',
          'border-slate-300 border-t-sky-700',
          className,
        )}
      />
      <span className="sr-only">{label}</span>
    </span>
  );
}
