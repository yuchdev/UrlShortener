import { useCallback } from 'react';

import {
  customDateRange,
  dateRangeCodec,
  formatTimestamp,
  presetDateRange,
  resolveTimeRange,
  type DateRangeState,
  type TimeBucket,
  type TimeRange,
  type TimeRangePreset,
  type TimestampStyle,
  type TimezoneMode,
} from '../model/analytics';
import { useSearchParamsState } from './useSearchParamsState';

/** The global time-range selection plus its transitions. */
export interface DateRangeControls {
  /**
   * The validated selection. Put **this** in a query key (see
   * `buildQueryKey`), not the resolved timestamps.
   */
  dateRange: DateRangeState;
  /** Selects a rolling preset; the bucket resets to the preset's default. */
  setPreset: (preset: TimeRangePreset) => void;
  /**
   * Selects whole calendar days, read in the current timezone mode.
   *
   * @param from First day, `YYYY-MM-DD`.
   * @param to Last day, `YYYY-MM-DD`.
   * @returns `false`, leaving the selection unchanged, when a date is
   *   malformed or `from` is after `to`. A range over 366 days is accepted
   *   and shortened from the start.
   */
  setCustomRange: (from: string, to: string) => boolean;
  /** Changes the aggregation bucket (`hour|day|week`). */
  setBucket: (bucket: TimeBucket) => void;
  /** Switches between Local and UTC. */
  setTimezone: (timezone: TimezoneMode) => void;
  /**
   * Resolves the selection into wire parameters (`from` / `to` in UTC epoch
   * seconds, `bucket`, `timezone`). Call it inside a query function.
   *
   * @param nowMs Current time; defaults to `Date.now()`.
   */
  resolve: (nowMs?: number) => TimeRange;
  /**
   * Formats a server timestamp in the selected timezone mode.
   *
   * @param epochSeconds UTC epoch seconds.
   * @param style `datetime` (default) or `date`.
   */
  format: (epochSeconds: number, style?: TimestampStyle) => string;
}

/**
 * The global time range, held in the URL (`range`, `from`, `to`, `bucket`,
 * `tz`) and built on {@link useSearchParamsState}. The shell route carries
 * these keys across page navigation, so the selection follows the operator
 * and a copied link reproduces the view.
 *
 * @returns The current selection and its transitions; each transition
 *   pushes one history entry.
 */
export function useDateRange(): DateRangeControls {
  const [dateRange, setDateRange] = useSearchParamsState(dateRangeCodec);

  const setPreset = useCallback(
    (preset: TimeRangePreset) => {
      setDateRange((previous) => presetDateRange(preset, previous.timezone));
    },
    [setDateRange],
  );

  const setCustomRange = useCallback(
    (from: string, to: string) => {
      if (customDateRange(from, to) === undefined) {
        return false;
      }
      setDateRange(
        (previous) =>
          customDateRange(from, to, previous.timezone) ?? previous,
      );
      return true;
    },
    [setDateRange],
  );

  const setBucket = useCallback(
    (bucket: TimeBucket) => {
      setDateRange((previous) => ({ ...previous, bucket }));
    },
    [setDateRange],
  );

  const setTimezone = useCallback(
    (timezone: TimezoneMode) => {
      setDateRange((previous) => ({ ...previous, timezone }));
    },
    [setDateRange],
  );

  const resolve = useCallback(
    (nowMs?: number) => resolveTimeRange(dateRange, nowMs),
    [dateRange],
  );

  const format = useCallback(
    (epochSeconds: number, style?: TimestampStyle) =>
      formatTimestamp(epochSeconds, dateRange.timezone, style),
    [dateRange.timezone],
  );

  return {
    dateRange,
    setPreset,
    setCustomRange,
    setBucket,
    setTimezone,
    resolve,
    format,
  };
}
