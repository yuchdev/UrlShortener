import {
  parseEnumParam,
  type RawSearch,
  type SearchParamsCodec,
  type SearchPatch,
} from './searchParams';

/**
 * Time-range model of every analytics request (plan.md C3, ADR 0004 §5/§12).
 *
 * Two layers, converted at the edge:
 *  - {@link DateRangeState} is what the operator selected and what the URL
 *    holds: a rolling preset or a pair of calendar dates, plus a bucket and
 *    a Local/UTC mode;
 *  - {@link TimeRange} is the wire shape (`from`, `to`, `bucket`,
 *    `timezone`): UTC epoch seconds, resolved from the selection at request
 *    time.
 *
 * The Local/UTC mode decides how calendar dates are turned into instants
 * (local midnight vs. UTC midnight), which zone the server buckets in, and
 * how timestamps are displayed.
 */

/** Bucket vocabulary. There is no `minute` bucket. */
export const TIME_BUCKETS = ['hour', 'day', 'week'] as const;

/** A time bucket. */
export type TimeBucket = (typeof TIME_BUCKETS)[number];

/** Timezone modes of the global selector. */
export const TIMEZONE_MODES = ['local', 'utc'] as const;

/** A timezone mode. */
export type TimezoneMode = (typeof TIMEZONE_MODES)[number];

/** Rolling presets of the global time-range selector. */
export const TIME_RANGE_PRESETS = ['24h', '7d', '30d', '90d'] as const;

/** A rolling preset. */
export type TimeRangePreset = (typeof TIME_RANGE_PRESETS)[number];

/** Seconds in a day. */
export const SECONDS_PER_DAY = 86_400;
/** Longest range the server accepts, in days (`AggregateQueryValidator`). */
export const MAX_RANGE_DAYS = 366;
/** Longest range the server accepts, in seconds. */
export const MAX_RANGE_SECONDS = MAX_RANGE_DAYS * SECONDS_PER_DAY;

/**
 * Largest `from` / `to` the server accepts, UTC epoch seconds
 * (2096-10-02T07:06:40Z); anything above is `400 invalid_request`. The
 * model never produces a larger value: see {@link MAX_ISO_DATE} and
 * {@link resolveTimeRange}.
 */
export const MAX_EPOCH_SECONDS = 4_000_000_000;

/** Preset used when the URL names none. */
export const DEFAULT_TIME_RANGE_PRESET: TimeRangePreset = '24h';
/** Timezone mode used when the URL names none. */
export const DEFAULT_TIMEZONE_MODE: TimezoneMode = 'local';

const PRESET_SECONDS: Readonly<Record<TimeRangePreset, number>> = {
  '24h': SECONDS_PER_DAY,
  '7d': 7 * SECONDS_PER_DAY,
  '30d': 30 * SECONDS_PER_DAY,
  '90d': 90 * SECONDS_PER_DAY,
};

/**
 * The wire time range, sent as query parameters unchanged.
 */
export interface TimeRange {
  /** Range start, UTC epoch seconds (inclusive). */
  from: number;
  /** Range end, UTC epoch seconds; never before `from`. */
  to: number;
  /** Aggregation bucket. */
  bucket: TimeBucket;
  /** IANA zone the server aligns day/week buckets to (`UTC` in UTC mode). */
  timezone: string;
}

/** A rolling range ending "now". */
export interface PresetDateRange {
  /** Discriminator. */
  kind: 'preset';
  /** The selected preset. */
  preset: TimeRangePreset;
  /** Aggregation bucket. */
  bucket: TimeBucket;
  /** Timezone mode. */
  timezone: TimezoneMode;
}

/** A fixed range of whole calendar days, both ends inclusive. */
export interface CustomDateRange {
  /** Discriminator. */
  kind: 'custom';
  /** First day, `YYYY-MM-DD`, read in the selected timezone mode. */
  from: string;
  /** Last day, `YYYY-MM-DD`; never before `from`, at most 366 days later. */
  to: string;
  /** Aggregation bucket. */
  bucket: TimeBucket;
  /** Timezone mode. */
  timezone: TimezoneMode;
}

/** The operator's time-range selection (URL state). */
export type DateRangeState = PresetDateRange | CustomDateRange;

/** Why a {@link TimeRange} would be refused with `invalid_request`. */
export type TimeRangeIssue =
  | 'invalid_timestamp'
  | 'from_after_to'
  | 'range_too_long'
  | 'invalid_bucket';

interface CalendarDate {
  year: number;
  month: number;
  day: number;
}

/**
 * Last calendar day a custom range may name, as days since the epoch: two
 * days before the one holding {@link MAX_EPOCH_SECONDS}, so that the last
 * second of the day stays below the cap in every timezone (local midnight
 * is at most 14 hours away from UTC midnight).
 */
const MAX_DAY_NUMBER = Math.floor(MAX_EPOCH_SECONDS / SECONDS_PER_DAY) - 2;

/**
 * Last calendar day a custom range may name (`2096-09-30`); a later date
 * is treated like a malformed one.
 */
export const MAX_ISO_DATE = new Date(MAX_DAY_NUMBER * SECONDS_PER_DAY * 1000)
  .toISOString()
  .slice(0, 10);

function parseIsoDate(value: string | undefined): CalendarDate | undefined {
  const match =
    value === undefined ? null : /^(\d{4})-(\d{2})-(\d{2})$/.exec(value);
  if (match === null) {
    return undefined;
  }
  const year = Number(match[1]);
  const month = Number(match[2]);
  const day = Number(match[3]);
  const probe = new Date(Date.UTC(year, month - 1, day));
  if (
    year < 1970 ||
    probe.getTime() > MAX_DAY_NUMBER * SECONDS_PER_DAY * 1000 ||
    probe.getUTCFullYear() !== year ||
    probe.getUTCMonth() !== month - 1 ||
    probe.getUTCDate() !== day
  ) {
    return undefined;
  }
  return { year, month, day };
}

/** Days since the epoch of a calendar date (zone-independent ordinal). */
function dayNumber(date: CalendarDate): number {
  return Math.round(
    Date.UTC(date.year, date.month - 1, date.day) / (SECONDS_PER_DAY * 1000),
  );
}

function isoFromDayNumber(days: number): string {
  return new Date(days * SECONDS_PER_DAY * 1000).toISOString().slice(0, 10);
}

/**
 * Tells whether text is a real `YYYY-MM-DD` calendar date.
 *
 * @param value Untrusted text.
 * @returns `true` for an existing date from 1970 up to
 *   {@link MAX_ISO_DATE}.
 */
export function isIsoDate(value: string | undefined): value is string {
  return parseIsoDate(value) !== undefined;
}

/**
 * Epoch seconds of midnight starting a calendar day.
 *
 * @param date The day, plus `offsetDays` days.
 * @param offsetDays Whole days to add (`1` gives the next midnight).
 * @param timezone `utc` for UTC midnight, `local` for the browser's zone
 *   (daylight-saving shifts included).
 */
function startOfDaySeconds(
  date: CalendarDate,
  offsetDays: number,
  timezone: TimezoneMode,
): number {
  const day = date.day + offsetDays;
  const millis =
    timezone === 'utc'
      ? Date.UTC(date.year, date.month - 1, day)
      : new Date(date.year, date.month - 1, day).getTime();
  return Math.floor(millis / 1000);
}

/**
 * The bucket that suits a range length.
 *
 * @param spanSeconds Range length in seconds.
 * @returns `hour` up to 2 days, `day` up to 92 days, else `week`.
 */
export function defaultBucketForSpan(spanSeconds: number): TimeBucket {
  if (spanSeconds <= 2 * SECONDS_PER_DAY) {
    return 'hour';
  }
  if (spanSeconds <= 92 * SECONDS_PER_DAY) {
    return 'day';
  }
  return 'week';
}

/** Length of one bucket, in seconds. */
export const BUCKET_SECONDS: Readonly<Record<TimeBucket, number>> = {
  hour: 3600,
  day: SECONDS_PER_DAY,
  week: 7 * SECONDS_PER_DAY,
};

/**
 * Most points one series may hold: 31 days of hourly buckets. A range may
 * not be combined with a bucket that would exceed it.
 */
export const MAX_SERIES_POINTS = 744;

/**
 * Tells whether a bucket is fine enough to be useful yet coarse enough not
 * to request an absurd number of points for a range.
 *
 * @param bucket The candidate bucket.
 * @param spanSeconds Range length in seconds.
 * @returns `true` when the range holds at most {@link MAX_SERIES_POINTS}
 *   buckets: `hour` up to 31 days; `day` and `week` always (the range is
 *   capped at 366 days).
 */
export function isBucketAllowed(
  bucket: TimeBucket,
  spanSeconds: number,
): boolean {
  return Math.ceil(spanSeconds / BUCKET_SECONDS[bucket]) <= MAX_SERIES_POINTS;
}

function spanSeconds(
  range:
    | Pick<PresetDateRange, 'kind' | 'preset'>
    | Pick<CustomDateRange, 'kind' | 'from' | 'to'>,
): number {
  if (range.kind === 'preset') {
    return PRESET_SECONDS[range.preset];
  }
  const from = parseIsoDate(range.from);
  const to = parseIsoDate(range.to);
  if (from === undefined || to === undefined) {
    return SECONDS_PER_DAY;
  }
  return (dayNumber(to) - dayNumber(from) + 1) * SECONDS_PER_DAY;
}

/** The requested bucket when the span allows it, else the span's default. */
function bucketForSpan(
  bucket: TimeBucket | undefined,
  span: number,
): TimeBucket {
  return bucket !== undefined && isBucketAllowed(bucket, span)
    ? bucket
    : defaultBucketForSpan(span);
}

/**
 * Length of a selection, in seconds.
 *
 * @param state The selection.
 * @returns The preset's length, or the whole days of a custom range.
 */
export function dateRangeSpanSeconds(state: DateRangeState): number {
  return spanSeconds(state);
}

/**
 * The buckets a selection may be combined with (see
 * {@link isBucketAllowed}).
 *
 * @param state The selection.
 * @returns The allowed buckets, in vocabulary order; never empty.
 */
export function allowedBuckets(state: DateRangeState): TimeBucket[] {
  const span = spanSeconds(state);
  return TIME_BUCKETS.filter((bucket) => isBucketAllowed(bucket, span));
}

/**
 * Builds a preset selection.
 *
 * @param preset The rolling preset.
 * @param timezone Timezone mode.
 * @param bucket Bucket; defaults to the one that suits the preset, which
 *   also replaces a bucket the preset does not allow ({@link isBucketAllowed}).
 * @returns The selection.
 */
export function presetDateRange(
  preset: TimeRangePreset = DEFAULT_TIME_RANGE_PRESET,
  timezone: TimezoneMode = DEFAULT_TIMEZONE_MODE,
  bucket?: TimeBucket,
): PresetDateRange {
  return {
    kind: 'preset',
    preset,
    bucket: bucketForSpan(bucket, PRESET_SECONDS[preset]),
    timezone,
  };
}

/**
 * Builds a validated custom selection.
 *
 * @param from First day, `YYYY-MM-DD`.
 * @param to Last day, `YYYY-MM-DD`.
 * @param timezone Timezone mode.
 * @param bucket Bucket; defaults to the one that suits the length, which
 *   also replaces a bucket the length does not allow.
 * @returns The selection, with `from` moved forward when the range exceeds
 *   366 days; `undefined` when a date is malformed, lies before 1970 or
 *   after {@link MAX_ISO_DATE}, or `from` is after `to`.
 */
export function customDateRange(
  from: string | undefined,
  to: string | undefined,
  timezone: TimezoneMode = DEFAULT_TIMEZONE_MODE,
  bucket?: TimeBucket,
): CustomDateRange | undefined {
  const first = parseIsoDate(from);
  const last = parseIsoDate(to);
  if (first === undefined || last === undefined) {
    return undefined;
  }
  const lastDay = dayNumber(last);
  let firstDay = dayNumber(first);
  if (firstDay > lastDay) {
    return undefined;
  }
  firstDay = Math.max(firstDay, lastDay - (MAX_RANGE_DAYS - 1));
  const range = {
    kind: 'custom' as const,
    from: isoFromDayNumber(firstDay),
    to: isoFromDayNumber(lastDay),
  };
  return {
    ...range,
    bucket: bucketForSpan(bucket, spanSeconds(range)),
    timezone,
  };
}

/** The selection used when the URL carries none (last 24 hours, local). */
export const DEFAULT_DATE_RANGE: PresetDateRange = presetDateRange();

/**
 * Repairs a selection of unknown quality.
 *
 * @param state A selection, e.g. one assembled by a form.
 * @returns The same selection when valid; a custom range that is too long is
 *   shortened; one that is malformed or reversed becomes the default preset
 *   (keeping the timezone mode).
 */
export function normalizeDateRange(state: DateRangeState): DateRangeState {
  const timezone =
    parseEnumParam(state.timezone, TIMEZONE_MODES) ?? DEFAULT_TIMEZONE_MODE;
  const bucket = parseEnumParam(state.bucket, TIME_BUCKETS);
  if (state.kind === 'custom') {
    const custom = customDateRange(state.from, state.to, timezone, bucket);
    if (custom !== undefined) {
      return custom;
    }
    return presetDateRange(DEFAULT_TIME_RANGE_PRESET, timezone);
  }
  return presetDateRange(
    parseEnumParam(state.preset, TIME_RANGE_PRESETS) ??
      DEFAULT_TIME_RANGE_PRESET,
    timezone,
    bucket,
  );
}

/** URL keys of the global time range. They follow the operator across pages. */
export const DATE_RANGE_SEARCH_KEYS = [
  'range',
  'from',
  'to',
  'bucket',
  'tz',
] as const;

/** URL value of `range` that selects the `from`/`to` calendar dates. */
export const CUSTOM_RANGE_VALUE = 'custom';

/**
 * URL codec of the global time range.
 *
 * URL keys: `range` (`24h|7d|30d|90d|custom`), `from` / `to` (`YYYY-MM-DD`,
 * custom only), `bucket` (`hour|day|week`), `tz` (`local|utc`). Untrusted
 * input is repaired: an unknown preset, bucket (including `minute`) or mode
 * falls back to its default; a malformed or reversed custom range, or one
 * naming a day after {@link MAX_ISO_DATE}, falls back to the default
 * preset; a custom range over 366 days is shortened.
 */
export const dateRangeCodec: SearchParamsCodec<DateRangeState> = {
  keys: DATE_RANGE_SEARCH_KEYS,
  parse(raw: RawSearch): DateRangeState {
    const timezone =
      parseEnumParam(raw.tz, TIMEZONE_MODES) ?? DEFAULT_TIMEZONE_MODE;
    const bucket = parseEnumParam(raw.bucket, TIME_BUCKETS);
    if (raw.range === CUSTOM_RANGE_VALUE) {
      const custom = customDateRange(raw.from, raw.to, timezone, bucket);
      if (custom !== undefined) {
        return custom;
      }
      return presetDateRange(DEFAULT_TIME_RANGE_PRESET, timezone);
    }
    return presetDateRange(
      parseEnumParam(raw.range, TIME_RANGE_PRESETS) ??
        DEFAULT_TIME_RANGE_PRESET,
      timezone,
      bucket,
    );
  },
  serialize(state: DateRangeState): SearchPatch {
    const value = normalizeDateRange(state);
    const patch: SearchPatch = {};
    if (value.kind === 'custom') {
      patch.range = CUSTOM_RANGE_VALUE;
      patch.from = value.from;
      patch.to = value.to;
    } else if (value.preset !== DEFAULT_TIME_RANGE_PRESET) {
      patch.range = value.preset;
    }
    if (value.bucket !== defaultBucketForSpan(spanSeconds(value))) {
      patch.bucket = value.bucket;
    }
    if (value.timezone !== DEFAULT_TIMEZONE_MODE) {
      patch.tz = value.timezone;
    }
    return patch;
  },
};

/**
 * What the server accepts as a `timezone` value (`isValidTimezoneName`):
 * 1-64 characters of `[A-Za-z0-9_+-/]`, not starting or ending with `/`.
 */
const WIRE_TIMEZONE = /^(?!\/)[A-Za-z0-9_+/-]{1,64}(?<!\/)$/;

/**
 * The browser's IANA timezone name.
 *
 * @returns The zone, or `UTC` when the platform does not report one or
 *   reports a name the server would refuse (`400 invalid_request`).
 */
export function browserTimeZone(): string {
  try {
    const zone = new Intl.DateTimeFormat().resolvedOptions().timeZone;
    return WIRE_TIMEZONE.test(zone) ? zone : 'UTC';
  } catch {
    return 'UTC';
  }
}

/**
 * Resolves a selection into the wire range. Call it when the request is
 * issued, not when a query key is built: a preset resolves against "now".
 *
 * @param state The selection.
 * @param nowMs Current time in epoch milliseconds.
 * @param localTimeZone IANA zone reported for `local` mode.
 * @returns A range that always passes {@link validateTimeRange}: a preset
 *   ends at `nowMs`; a custom range runs from midnight starting `from` to
 *   the last second of `to` in the selected mode, shortened from the start
 *   if a daylight-saving shift pushes it over the 366-day cap. Neither end
 *   ever exceeds {@link MAX_EPOCH_SECONDS} (a clock set absurdly far ahead
 *   is clamped), and `from` is never negative or after `to`.
 */
export function resolveTimeRange(
  state: DateRangeState,
  nowMs: number = Date.now(),
  localTimeZone: string = browserTimeZone(),
): TimeRange {
  const value = normalizeDateRange(state);
  const timezone = value.timezone === 'utc' ? 'UTC' : localTimeZone;
  let from: number;
  let to: number;
  if (value.kind === 'preset') {
    // Clamped first, so a preset keeps its length under an absurd clock.
    to = Math.min(Math.max(0, Math.floor(nowMs / 1000)), MAX_EPOCH_SECONDS);
    from = to - PRESET_SECONDS[value.preset];
  } else {
    // Both dates were validated by normalizeDateRange.
    const first = parseIsoDate(value.from) ?? { year: 1970, month: 1, day: 1 };
    const last = parseIsoDate(value.to) ?? first;
    from = startOfDaySeconds(first, 0, value.timezone);
    to = startOfDaySeconds(last, 1, value.timezone) - 1;
  }
  to = Math.min(Math.max(0, to), MAX_EPOCH_SECONDS);
  from = Math.max(0, Math.min(from, to), to - MAX_RANGE_SECONDS);
  return { from, to, bucket: value.bucket, timezone };
}

/**
 * Checks a wire range against the server rules.
 *
 * @param range Candidate range (fields may be of any quality).
 * @returns `null` when acceptable, else the first rule it breaks:
 *   non-integer or negative timestamps or one above
 *   {@link MAX_EPOCH_SECONDS}, `from` after `to`, a span over 366 days, or a
 *   bucket outside `hour|day|week`.
 */
export function validateTimeRange(
  range: Readonly<{ from: number; to: number; bucket: string }>,
): TimeRangeIssue | null {
  if (
    !Number.isSafeInteger(range.from) ||
    !Number.isSafeInteger(range.to) ||
    range.from < 0 ||
    range.to < 0 ||
    range.from > MAX_EPOCH_SECONDS ||
    range.to > MAX_EPOCH_SECONDS
  ) {
    return 'invalid_timestamp';
  }
  if (range.from > range.to) {
    return 'from_after_to';
  }
  if (range.to - range.from > MAX_RANGE_SECONDS) {
    return 'range_too_long';
  }
  if (parseEnumParam(range.bucket, TIME_BUCKETS) === undefined) {
    return 'invalid_bucket';
  }
  return null;
}

/** How much of a timestamp {@link formatTimestamp} shows. */
export type TimestampStyle = 'datetime' | 'date';

const formatters = new Map<string, Intl.DateTimeFormat>();

/**
 * Formats a server timestamp for display in the selected timezone mode.
 *
 * @param epochSeconds UTC epoch seconds, as the API reports them.
 * @param timezone `utc` to show UTC, `local` for the browser's zone.
 * @param style `datetime` (date, time and zone label) or `date`.
 * @param locale BCP 47 locale; defaults to the browser's.
 * @returns The formatted text, or an empty string for a non-finite input.
 */
export function formatTimestamp(
  epochSeconds: number,
  timezone: TimezoneMode,
  style: TimestampStyle = 'datetime',
  locale?: string,
): string {
  if (!Number.isFinite(epochSeconds)) {
    return '';
  }
  const cacheKey = `${locale ?? ''}|${timezone}|${style}`;
  let formatter = formatters.get(cacheKey);
  if (formatter === undefined) {
    formatter = new Intl.DateTimeFormat(locale, {
      year: 'numeric',
      month: 'short',
      day: '2-digit',
      ...(style === 'datetime'
        ? {
            hour: '2-digit',
            minute: '2-digit',
            hourCycle: 'h23',
            timeZoneName: 'short',
          }
        : {}),
      ...(timezone === 'utc' ? { timeZone: 'UTC' } : {}),
    });
    formatters.set(cacheKey, formatter);
  }
  return formatter.format(new Date(epochSeconds * 1000));
}
