import { useId, useState, type FormEvent } from 'react';

import { useDateRange } from '../../hooks/useDateRange';
import {
  allowedBuckets,
  CUSTOM_RANGE_VALUE,
  MAX_ISO_DATE,
  MAX_RANGE_DAYS,
  MAX_SERIES_POINTS,
  TIME_BUCKETS,
  TIME_RANGE_PRESETS,
  TIMEZONE_MODES,
  type TimeBucket,
} from '../../model/analytics';
import { parseEnumParam } from '../../model/searchParams';
import { TIME_RANGE_OPTIONS, TIMEZONE_OPTIONS } from '../layout/TopBar';
import { Button } from '../ui/Button';

/** Props of {@link DateRangePicker}. */
export interface DateRangePickerProps {
  /**
   * Shows the timezone selector. Defaults to `true`; pass `false` where the
   * top bar's selector is enough.
   */
  showTimezone?: boolean;
  /** Shows the bucket selector. Defaults to `true`. */
  showBucket?: boolean;
}

const BUCKET_LABELS: Readonly<Record<TimeBucket, string>> = {
  hour: 'Hour',
  day: 'Day',
  week: 'Week',
};

const CONTROL_CLASS =
  'rounded-md border border-slate-300 bg-white px-2 py-1.5 text-sm ' +
  'text-slate-900 focus-visible:outline-2 focus-visible:outline-offset-1 ' +
  'focus-visible:outline-sky-600';

const LABEL_CLASS = 'text-sm font-medium text-slate-700';

/**
 * Editor of the global time range: preset or custom calendar days, bucket
 * (`hour`, `day` or `week` only) and timezone. A bucket that would ask for
 * more than `MAX_SERIES_POINTS` points for the selected range is disabled.
 *
 * It edits the same URL state (`range`, `from`, `to`, `bucket`, `tz`) as
 * the top bar's selectors, through `useDateRange`, so both always agree and
 * the selection follows the operator from page to page. A custom range is
 * validated by the model: an impossible or inverted range is refused with a
 * message, and a span over 366 days is shortened to the last 366 days.
 */
export function DateRangePicker({
  showTimezone = true,
  showBucket = true,
}: DateRangePickerProps) {
  const { dateRange, setPreset, setCustomRange, setBucket, setTimezone } =
    useDateRange();
  const rangeId = useId();
  const fromId = useId();
  const toId = useId();
  const bucketId = useId();
  const timezoneId = useId();
  const errorId = useId();
  const bucketHintId = useId();
  const buckets = allowedBuckets(dateRange);

  const committedFrom = dateRange.kind === 'custom' ? dateRange.from : '';
  const committedTo = dateRange.kind === 'custom' ? dateRange.to : '';
  const committedKey = `${dateRange.kind}|${committedFrom}|${committedTo}`;
  const [seenKey, setSeenKey] = useState(committedKey);
  const [customOpen, setCustomOpen] = useState(dateRange.kind === 'custom');
  const [from, setFrom] = useState(committedFrom);
  const [to, setTo] = useState(committedTo);
  const [invalid, setInvalid] = useState(false);

  // Derived state: follow a range changed elsewhere (top bar, Back/Forward).
  if (committedKey !== seenKey) {
    setSeenKey(committedKey);
    setCustomOpen(dateRange.kind === 'custom');
    setFrom(committedFrom);
    setTo(committedTo);
    setInvalid(false);
  }

  const handleRangeChange = (value: string) => {
    if (value === CUSTOM_RANGE_VALUE) {
      setCustomOpen(true);
      return;
    }
    const preset = parseEnumParam(value, TIME_RANGE_PRESETS);
    if (preset !== undefined) {
      setCustomOpen(false);
      setInvalid(false);
      setPreset(preset);
    }
  };

  const handleApply = (event: FormEvent) => {
    event.preventDefault();
    setInvalid(!setCustomRange(from, to));
  };

  return (
    <form
      aria-label="Date range"
      className="flex flex-wrap items-end gap-3"
      onSubmit={handleApply}
      noValidate
    >
      <div className="flex flex-col gap-1">
        <label htmlFor={rangeId} className={LABEL_CLASS}>
          Range
        </label>
        <select
          id={rangeId}
          className={CONTROL_CLASS}
          value={
            customOpen || dateRange.kind === 'custom'
              ? CUSTOM_RANGE_VALUE
              : dateRange.preset
          }
          onChange={(event) => {
            handleRangeChange(event.target.value);
          }}
        >
          {TIME_RANGE_OPTIONS.map((option) => (
            <option key={option.value} value={option.value}>
              {option.label}
            </option>
          ))}
          <option value={CUSTOM_RANGE_VALUE}>Custom range</option>
        </select>
      </div>

      {customOpen && (
        <>
          <div className="flex flex-col gap-1">
            <label htmlFor={fromId} className={LABEL_CLASS}>
              From
            </label>
            <input
              id={fromId}
              type="date"
              min="1970-01-01"
              max={MAX_ISO_DATE}
              className={CONTROL_CLASS}
              value={from}
              aria-invalid={invalid ? true : undefined}
              aria-describedby={invalid ? errorId : undefined}
              onChange={(event) => {
                setFrom(event.target.value);
              }}
            />
          </div>
          <div className="flex flex-col gap-1">
            <label htmlFor={toId} className={LABEL_CLASS}>
              To
            </label>
            <input
              id={toId}
              type="date"
              min="1970-01-01"
              max={MAX_ISO_DATE}
              className={CONTROL_CLASS}
              value={to}
              aria-invalid={invalid ? true : undefined}
              aria-describedby={invalid ? errorId : undefined}
              onChange={(event) => {
                setTo(event.target.value);
              }}
            />
          </div>
          <Button type="submit" variant="secondary">
            Apply range
          </Button>
        </>
      )}

      {showBucket && (
        <div className="flex flex-col gap-1">
          <label htmlFor={bucketId} className={LABEL_CLASS}>
            Bucket
          </label>
          <select
            id={bucketId}
            className={CONTROL_CLASS}
            value={dateRange.bucket}
            aria-describedby={
              buckets.length < TIME_BUCKETS.length ? bucketHintId : undefined
            }
            onChange={(event) => {
              const bucket = parseEnumParam(event.target.value, TIME_BUCKETS);
              if (bucket !== undefined) {
                setBucket(bucket);
              }
            }}
          >
            {TIME_BUCKETS.map((bucket) => {
              const allowed = buckets.includes(bucket);
              return (
                <option key={bucket} value={bucket} disabled={!allowed}>
                  {allowed
                    ? BUCKET_LABELS[bucket]
                    : `${BUCKET_LABELS[bucket]} (range too long)`}
                </option>
              );
            })}
          </select>
          {buckets.length < TIME_BUCKETS.length && (
            <p id={bucketHintId} className="text-xs text-slate-600">
              A chart holds at most {MAX_SERIES_POINTS} points: hourly buckets
              need a range of 31 days or less.
            </p>
          )}
        </div>
      )}

      {showTimezone && (
        <div className="flex flex-col gap-1">
          <label htmlFor={timezoneId} className={LABEL_CLASS}>
            Display timezone
          </label>
          <select
            id={timezoneId}
            className={CONTROL_CLASS}
            value={dateRange.timezone}
            onChange={(event) => {
              const mode = parseEnumParam(event.target.value, TIMEZONE_MODES);
              if (mode !== undefined) {
                setTimezone(mode);
              }
            }}
          >
            {TIMEZONE_OPTIONS.map((option) => (
              <option key={option.value} value={option.value}>
                {option.label}
              </option>
            ))}
          </select>
        </div>
      )}

      {invalid && (
        <p id={errorId} role="alert" className="w-full text-xs text-red-700">
          Enter two valid dates, with From not after To (at most{' '}
          {MAX_RANGE_DAYS} days).
        </p>
      )}
    </form>
  );
}
