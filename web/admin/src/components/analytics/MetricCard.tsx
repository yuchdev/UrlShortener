import {
  formatCompactCount,
  formatCount,
} from '../../model/analyticsOverview';
import { cn } from '../ui/cn';
import { StatusBadge } from './StatusBadge';

/** Change of a metric against a reference period. */
export interface MetricDelta {
  /** Which way the metric moved. */
  direction: 'up' | 'down' | 'flat';
  /** The change in words, e.g. `12.5% vs. previous 7 days`. */
  text: string;
}

/** Props of {@link MetricCard}. */
export interface MetricCardProps {
  /** What is counted, e.g. `Total redirects`. */
  label: string;
  /** The count. Ignored while `notCollected` is set. */
  value: number;
  /**
   * The number is not measured yet (its source is not being written), so a
   * `0` from the server would mislead: the card says "Not collected yet"
   * instead of showing a number.
   */
  notCollected?: boolean;
  /** Secondary line, e.g. `98.5% of redirects`. */
  detail?: string;
  /**
   * Optional change indicator. No page passes it yet: its consumer is
   * Task 04.0 (per-link analytics, change against the previous period).
   * Do not remove it as dead code.
   */
  delta?: MetricDelta;
  /** Dims the value: it comes from an earlier result. */
  dimmed?: boolean;
}

const DELTA_SYMBOL: Readonly<Record<MetricDelta['direction'], string>> = {
  up: '▲',
  down: '▼',
  flat: '■',
};

const DELTA_WORD: Readonly<Record<MetricDelta['direction'], string>> = {
  up: 'Up',
  down: 'Down',
  flat: 'No change',
};

/**
 * One headline number. A large count is shortened (`1.2M`) with the exact
 * figure in the `title` and for screen readers; zero is shown as `0`.
 */
export function MetricCard({
  label,
  value,
  notCollected = false,
  detail,
  delta,
  dimmed = false,
}: MetricCardProps) {
  const full = formatCount(value);
  const compact = formatCompactCount(value);
  return (
    <div
      role="group"
      aria-label={label}
      data-state={notCollected ? 'not-collected' : 'value'}
      className="flex min-w-0 flex-col gap-1 rounded-lg border border-slate-200 bg-white p-4 shadow-sm"
    >
      <p className="text-sm font-medium text-slate-600">{label}</p>
      {notCollected ? (
        <>
          <p className="py-1">
            <StatusBadge>Not collected yet</StatusBadge>
          </p>
          <p className="text-xs text-slate-600">
            No tracking data was recorded for this range.
          </p>
        </>
      ) : (
        <>
          <p
            data-testid="metric-value"
            title={full}
            className={cn(
              'truncate text-2xl font-semibold text-slate-900 tabular-nums',
              dimmed && 'opacity-60',
            )}
          >
            <span aria-hidden={compact === full ? undefined : 'true'}>
              {compact}
            </span>
            {compact !== full && <span className="sr-only">{full}</span>}
          </p>
          {detail !== undefined && (
            <p className="text-xs text-slate-600">{detail}</p>
          )}
          {delta !== undefined && (
            <p className="text-xs text-slate-700">
              <span aria-hidden="true">{DELTA_SYMBOL[delta.direction]} </span>
              <span className="sr-only">{DELTA_WORD[delta.direction]}: </span>
              {delta.text}
            </p>
          )}
        </>
      )}
    </div>
  );
}

/** Placeholder of a {@link MetricCard} while the first result loads. */
export function MetricCardSkeleton() {
  return (
    <div
      aria-hidden="true"
      data-testid="metric-skeleton"
      className="flex flex-col gap-2 rounded-lg border border-slate-200 bg-white p-4 shadow-sm"
    >
      <div className="h-4 w-24 animate-pulse rounded bg-slate-200 motion-reduce:animate-none" />
      <div className="h-8 w-16 animate-pulse rounded bg-slate-200 motion-reduce:animate-none" />
    </div>
  );
}
