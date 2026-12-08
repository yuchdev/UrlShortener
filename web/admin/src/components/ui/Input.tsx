import { useId, type InputHTMLAttributes, type Ref } from 'react';

import { cn } from './cn';

export interface InputProps extends InputHTMLAttributes<HTMLInputElement> {
  /** Visible label; always rendered so the control is labelled. */
  label: string;
  /** Validation message; marks the input invalid and is announced. */
  error?: string;
  /** Helper text rendered under the input. */
  hint?: string;
  /** Ref to the underlying `<input>` (e.g. to focus it). */
  ref?: Ref<HTMLInputElement>;
}

/** Labelled text input with optional hint and error message. */
export function Input({
  label,
  error,
  hint,
  id,
  className,
  ...rest
}: InputProps) {
  const generatedId = useId();
  const inputId = id ?? generatedId;
  const hintId = `${inputId}-hint`;
  const errorId = `${inputId}-error`;
  const describedBy =
    [hint !== undefined && hintId, error !== undefined && errorId]
      .filter(Boolean)
      .join(' ') || undefined;

  return (
    <div className="flex flex-col gap-1">
      <label htmlFor={inputId} className="text-sm font-medium text-slate-700">
        {label}
      </label>
      <input
        id={inputId}
        aria-invalid={error !== undefined ? true : undefined}
        aria-describedby={describedBy}
        className={cn(
          'rounded-md border bg-white px-3 py-2 text-sm text-slate-900',
          'placeholder:text-slate-400 focus-visible:outline-2',
          'focus-visible:outline-offset-1 focus-visible:outline-sky-600',
          'disabled:cursor-not-allowed disabled:bg-slate-100',
          error !== undefined ? 'border-red-600' : 'border-slate-300',
          className,
        )}
        {...rest}
      />
      {hint !== undefined && (
        <p id={hintId} className="text-xs text-slate-500">
          {hint}
        </p>
      )}
      {error !== undefined && (
        <p id={errorId} role="alert" className="text-xs text-red-700">
          {error}
        </p>
      )}
    </div>
  );
}
