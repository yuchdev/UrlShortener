import { useDateRange } from '../../hooks/useDateRange';
import { parseServerTime } from '../../model/linkAnalytics';
import { UntrustedText } from '../ui/UntrustedText';

/** Props of {@link ServerTimestamp}. */
export interface ServerTimestampProps {
  /** RFC 3339 string, UTC epoch seconds, or `null` / absent for none. */
  value: string | number | null | undefined;
  /** Text for no value. Defaults to "Never". */
  emptyText?: string;
}

/**
 * A server timestamp in the operator's display timezone. A value that
 * cannot be read is shown as the server sent it, as plain text.
 */
export function ServerTimestamp({
  value,
  emptyText = 'Never',
}: ServerTimestampProps) {
  const { format } = useDateRange();
  if (value === null || value === undefined) {
    return <span className="text-slate-500">{emptyText}</span>;
  }
  const seconds = parseServerTime(value);
  if (seconds === undefined) {
    return <UntrustedText value={String(value)} />;
  }
  return (
    <time
      dateTime={new Date(seconds * 1000).toISOString()}
      className="whitespace-nowrap"
    >
      {format(seconds)}
    </time>
  );
}
