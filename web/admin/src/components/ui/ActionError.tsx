import type { ApiError } from '../../api/apiClient';
import {
  describeApiError,
  type ApiErrorDescription,
} from '../../api/queryApi';
import { Button } from './Button';

/** Props of {@link ActionError}. */
export interface ActionErrorProps {
  /** What was attempted, e.g. `Disabling link promo failed`. */
  summary: string;
  /** The failure. */
  error: ApiError;
  /** Offered as "Try again" when repeating the request can succeed. */
  onRetry?: () => void;
  /** The retry is already running. */
  retrying?: boolean;
  /**
   * Explains the failure in place of `describeApiError`, for a feature
   * whose routes give a code a meaning of their own.
   */
  describe?: (error: ApiError) => ApiErrorDescription;
}

/**
 * The failure of a mutation, announced as an alert: what was attempted,
 * the console's explanation (a `403` reads "Your role does not permit
 * this.", a `429` "Try again in N s."), the server's `error.code` and the
 * request id to quote. The state on screen is still the one from before
 * the attempt.
 */
export function ActionError({
  summary,
  error,
  onRetry,
  retrying = false,
  describe = describeApiError,
}: ActionErrorProps) {
  const described = describe(error);
  return (
    <div
      role="alert"
      className="flex flex-col gap-1 rounded-lg border border-red-200 bg-red-50 px-4 py-3 text-sm text-red-900"
    >
      <p className="font-semibold">
        {summary}: {described.title}
      </p>
      <p>{described.message}</p>
      <p className="text-xs">
        Code: <code className="font-mono">{error.code}</code>
        {described.requestId !== undefined && (
          <>
            {' · '}Request ID:{' '}
            <code className="font-mono">{described.requestId}</code>
          </>
        )}
      </p>
      {described.retryable && onRetry !== undefined && (
        <div className="mt-1">
          <Button
            variant="secondary"
            size="sm"
            aria-disabled={retrying}
            onClick={() => {
              if (!retrying) {
                onRetry();
              }
            }}
          >
            Try again
          </Button>
        </div>
      )}
    </div>
  );
}
