import { useId, useState } from 'react';

import { Button } from '../ui/Button';

/** Global time range presets offered by the TopBar selector. */
export const TIME_RANGE_OPTIONS = [
  { value: '24h', label: 'Last 24 hours' },
  { value: '7d', label: 'Last 7 days' },
  { value: '30d', label: 'Last 30 days' },
  { value: '90d', label: 'Last 90 days' },
] as const;

/** Timezone display modes offered by the TopBar selector. */
export const TIMEZONE_OPTIONS = [
  { value: 'local', label: 'Local' },
  { value: 'utc', label: 'UTC' },
] as const;

export interface TopBarProps {
  /** Environment label shown as a badge. */
  environment?: string;
  /** Logged-in username, from the session query. */
  username?: string;
  /** Role badge text, from the session query. */
  role?: string;
  /** Logout handler. The button is disabled while absent. */
  onLogout?: () => void;
  /**
   * Selected time range: a preset value or `'custom'`. When absent the
   * selector keeps its own state.
   */
  timeRange?: string;
  /** Called with the preset value the operator picked. */
  onTimeRangeChange?: (value: string) => void;
  /** Selected timezone mode. When absent the selector keeps its own state. */
  timezone?: string;
  /** Called with the timezone mode the operator picked. */
  onTimezoneChange?: (value: string) => void;
}

/** Value shown while a custom calendar range is selected. */
export const CUSTOM_TIME_RANGE_VALUE = 'custom';

const SELECT_CLASS =
  'rounded-md border border-slate-300 bg-white px-2 py-1.5 text-sm ' +
  'text-slate-900 focus-visible:outline-2 focus-visible:outline-offset-1 ' +
  'focus-visible:outline-sky-600';

const PLACEHOLDER = '—';

/**
 * Top bar: global time range selector, timezone selector (Local/UTC),
 * environment label, username, role badge and logout button.
 *
 * The selectors are controlled by `AdminLayout`, which keeps the selection
 * in the URL through `useDateRange`; rendered without those props they fall
 * back to local state. Identity fields and the logout handler are supplied
 * by `AdminLayout` from the session; they render placeholders when absent.
 */
export function TopBar({
  environment = 'Local',
  username,
  role,
  onLogout,
  timeRange: controlledTimeRange,
  onTimeRangeChange,
  timezone: controlledTimezone,
  onTimezoneChange,
}: TopBarProps) {
  const timeRangeId = useId();
  const timezoneId = useId();
  const [localTimeRange, setLocalTimeRange] = useState<string>('24h');
  const [localTimezone, setLocalTimezone] = useState<string>('local');
  const timeRange = controlledTimeRange ?? localTimeRange;
  const timezone = controlledTimezone ?? localTimezone;

  return (
    <header className="flex flex-wrap items-center gap-x-4 gap-y-2 border-b border-slate-200 bg-white px-4 py-2 md:px-6">
      <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
        <div className="flex items-center gap-2">
          <label
            htmlFor={timeRangeId}
            className="text-sm font-medium text-slate-600"
          >
            Time range
          </label>
          <select
            id={timeRangeId}
            className={SELECT_CLASS}
            value={timeRange}
            onChange={(event) => {
              setLocalTimeRange(event.target.value);
              onTimeRangeChange?.(event.target.value);
            }}
          >
            {TIME_RANGE_OPTIONS.map((option) => (
              <option key={option.value} value={option.value}>
                {option.label}
              </option>
            ))}
            {timeRange === CUSTOM_TIME_RANGE_VALUE && (
              <option value={CUSTOM_TIME_RANGE_VALUE}>Custom range</option>
            )}
          </select>
        </div>
        <div className="flex items-center gap-2">
          <label
            htmlFor={timezoneId}
            className="text-sm font-medium text-slate-600"
          >
            Timezone
          </label>
          <select
            id={timezoneId}
            className={SELECT_CLASS}
            value={timezone}
            onChange={(event) => {
              setLocalTimezone(event.target.value);
              onTimezoneChange?.(event.target.value);
            }}
          >
            {TIMEZONE_OPTIONS.map((option) => (
              <option key={option.value} value={option.value}>
                {option.label}
              </option>
            ))}
          </select>
        </div>
      </div>

      <div className="ml-auto flex flex-wrap items-center gap-3">
        <span
          data-testid="environment-label"
          title="Environment"
          className="rounded-md bg-amber-100 px-2 py-1 text-xs font-semibold tracking-wide text-amber-900 uppercase"
        >
          <span className="sr-only">Environment: </span>
          {environment}
        </span>
        <span
          data-testid="username"
          title="Signed-in user"
          className="text-sm font-medium text-slate-700"
        >
          <span className="sr-only">Signed in as: </span>
          {username ?? PLACEHOLDER}
        </span>
        <span
          data-testid="role-badge"
          title="Role"
          className="rounded-full bg-slate-200 px-2 py-0.5 text-xs font-semibold text-slate-700"
        >
          <span className="sr-only">Role: </span>
          {role ?? PLACEHOLDER}
        </span>
        <Button
          variant="secondary"
          size="sm"
          onClick={onLogout}
          disabled={onLogout === undefined}
        >
          Log out
        </Button>
      </div>
    </header>
  );
}
