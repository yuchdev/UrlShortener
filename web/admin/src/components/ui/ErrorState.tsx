import { Button } from './Button';

export interface ErrorStateProps {
  /** Short headline. Defaults to "Something went wrong". */
  title?: string;
  /** Optional detail message. Must already be safe to show to the operator. */
  message?: string;
  /** When provided, renders a "Try again" button invoking it. */
  onRetry?: () => void;
  /**
   * Correlation id of the failed request, shown verbatim so an operator can
   * quote it when looking the failure up in the server log.
   */
  requestId?: string;
}

/** Error panel announced to assistive technology, with optional retry. */
export function ErrorState({
  title = 'Something went wrong',
  message,
  onRetry,
  requestId,
}: ErrorStateProps) {
  return (
    <div
      role="alert"
      className="flex flex-col items-center gap-2 rounded-lg border border-red-200 bg-red-50 px-6 py-10 text-center"
    >
      <p className="text-base font-semibold text-red-900">{title}</p>
      {message !== undefined && (
        <p className="max-w-prose text-sm text-red-800">{message}</p>
      )}
      {requestId !== undefined && (
        <p className="text-xs text-red-800">
          Request ID: <code className="font-mono">{requestId}</code>
        </p>
      )}
      {onRetry !== undefined && (
        <div className="mt-2">
          <Button variant="secondary" onClick={onRetry}>
            Try again
          </Button>
        </div>
      )}
    </div>
  );
}
