import { ErrorState } from '../components/ui/ErrorState';
import { Spinner } from '../components/ui/Spinner';

/** Full-page loader shown while the session is being checked. */
export function SessionChecking() {
  return (
    <div className="flex min-h-full items-center justify-center p-6">
      <Spinner label="Checking session" className="h-8 w-8" />
    </div>
  );
}

interface SessionErrorProps {
  /** Re-reads the session from the server. */
  onRetry: () => void;
}

/** Full-page error shown when the session could not be determined. */
export function SessionError({ onRetry }: SessionErrorProps) {
  return (
    <div className="flex min-h-full items-center justify-center p-6">
      <ErrorState
        title="Unable to verify your session"
        message="The admin server did not answer as expected."
        onRetry={onRetry}
      />
    </div>
  );
}
