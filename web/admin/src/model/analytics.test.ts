import { describe, expect, it } from 'vitest';

import {
  browserTimeZone,
  customDateRange,
  dateRangeCodec,
  DEFAULT_DATE_RANGE,
  defaultBucketForSpan,
  formatTimestamp,
  isIsoDate,
  MAX_EPOCH_SECONDS,
  MAX_ISO_DATE,
  MAX_RANGE_SECONDS,
  normalizeDateRange,
  presetDateRange,
  resolveTimeRange,
  SECONDS_PER_DAY,
  TIME_BUCKETS,
  validateTimeRange,
  type DateRangeState,
} from './analytics';
import { readRawSearch, stringifySearchRecord } from './searchParams';

function parse(search: string): DateRangeState {
  return dateRangeCodec.parse(readRawSearch(search, dateRangeCodec.keys));
}

/** 2026-12-02T10:30:00Z */
const NOW_MS = Date.UTC(2026, 11, 2, 10, 30, 0);
const NOW_S = NOW_MS / 1000;

describe('bucket vocabulary', () => {
  it('is hour | day | week with no minute', () => {
    expect([...TIME_BUCKETS]).toEqual(['hour', 'day', 'week']);
    expect((TIME_BUCKETS as readonly string[]).includes('minute')).toBe(false);
  });

  it('picks a bucket that suits the span', () => {
    expect(defaultBucketForSpan(SECONDS_PER_DAY)).toBe('hour');
    expect(defaultBucketForSpan(7 * SECONDS_PER_DAY)).toBe('day');
    expect(defaultBucketForSpan(90 * SECONDS_PER_DAY)).toBe('day');
    expect(defaultBucketForSpan(366 * SECONDS_PER_DAY)).toBe('week');
  });
});

describe('isIsoDate', () => {
  it.each(['2026-01-01', '2024-02-29', '1970-01-01'])('accepts %s', (text) => {
    expect(isIsoDate(text)).toBe(true);
  });

  it.each([
    undefined,
    '',
    '2026-1-1',
    '2026-13-01',
    '2026-02-30',
    '2025-02-29',
    '1969-12-31',
    '2026-01-01T00:00:00Z',
    '01/02/2026',
    '1764671400',
  ])('rejects %j', (text) => {
    expect(isIsoDate(text)).toBe(false);
  });
});

describe('date range codec', () => {
  it('defaults to the last 24 hours, hourly, local', () => {
    expect(parse('')).toEqual({
      kind: 'preset',
      preset: '24h',
      bucket: 'hour',
      timezone: 'local',
    });
    expect(parse('')).toEqual(DEFAULT_DATE_RANGE);
  });

  it('reads a preset, bucket and timezone mode', () => {
    expect(parse('?range=30d&bucket=week&tz=utc')).toEqual({
      kind: 'preset',
      preset: '30d',
      bucket: 'week',
      timezone: 'utc',
    });
  });

  it('derives the bucket from the range when none is given', () => {
    expect(parse('?range=90d').bucket).toBe('day');
    expect(parse('?range=custom&from=2026-01-01&to=2026-12-31').bucket).toBe(
      'week',
    );
  });

  it.each([
    '?range=1y',
    '?range=',
    '?range=24H',
    '?bucket=minute',
    '?bucket=month',
    '?tz=Europe/Berlin',
    '?range=custom',
    '?range=custom&from=2026-02-01',
    '?range=custom&from=2026-02-10&to=2026-02-01',
    '?range=custom&from=yesterday&to=today',
    '?range=custom&from=2026-02-30&to=2026-03-01',
    '?from=2026-01-01&to=2026-01-31',
  ])('falls back to defaults for %s', (search) => {
    expect(parse(search)).toEqual(DEFAULT_DATE_RANGE);
  });

  it('keeps the valid parts when one part is invalid', () => {
    expect(parse('?range=7d&bucket=minute&tz=utc')).toEqual({
      kind: 'preset',
      preset: '7d',
      bucket: 'day',
      timezone: 'utc',
    });
    expect(parse('?range=custom&from=bad&to=worse&tz=utc')).toEqual(
      presetDateRange('24h', 'utc'),
    );
  });

  it('reads a custom calendar range', () => {
    expect(parse('?range=custom&from=2026-11-01&to=2026-11-30')).toEqual({
      kind: 'custom',
      from: '2026-11-01',
      to: '2026-11-30',
      bucket: 'day',
      timezone: 'local',
    });
  });

  it('accepts exactly 366 days and shortens anything longer', () => {
    // 2024 is a leap year: Jan 1 .. Dec 31 is 366 days.
    expect(parse('?range=custom&from=2024-01-01&to=2024-12-31')).toMatchObject({
      from: '2024-01-01',
      to: '2024-12-31',
    });
    expect(parse('?range=custom&from=2023-12-31&to=2024-12-31')).toMatchObject({
      from: '2024-01-01',
      to: '2024-12-31',
    });
    expect(parse('?range=custom&from=1999-01-01&to=2026-06-30')).toMatchObject({
      from: '2025-06-30',
      to: '2026-06-30',
    });
  });

  it('serialises only non-default values', () => {
    expect(dateRangeCodec.serialize(DEFAULT_DATE_RANGE)).toEqual({});
    expect(dateRangeCodec.serialize(presetDateRange('7d', 'utc'))).toEqual({
      range: '7d',
      tz: 'utc',
    });
    expect(
      dateRangeCodec.serialize(presetDateRange('7d', 'local', 'hour')),
    ).toEqual({ range: '7d', bucket: 'hour' });
    expect(
      dateRangeCodec.serialize({
        kind: 'custom',
        from: '2026-11-01',
        to: '2026-11-30',
        bucket: 'day',
        timezone: 'local',
      }),
    ).toEqual({ range: 'custom', from: '2026-11-01', to: '2026-11-30' });
  });

  it('round-trips through a query string', () => {
    const states: DateRangeState[] = [
      DEFAULT_DATE_RANGE,
      presetDateRange('90d', 'utc', 'week'),
      presetDateRange('30d', 'local', 'hour'),
      {
        kind: 'custom',
        from: '2026-01-15',
        to: '2026-03-01',
        bucket: 'week',
        timezone: 'utc',
      },
    ];
    for (const state of states) {
      const search = stringifySearchRecord(dateRangeCodec.serialize(state));
      expect(parse(search)).toEqual(state);
    }
  });
});

describe('customDateRange / normalizeDateRange', () => {
  it('rejects malformed and reversed ranges', () => {
    expect(customDateRange('2026-01-02', '2026-01-01')).toBeUndefined();
    expect(customDateRange(undefined, '2026-01-01')).toBeUndefined();
    expect(customDateRange('2026-01-01', 'soon')).toBeUndefined();
  });

  it('accepts a single day', () => {
    expect(customDateRange('2026-01-01', '2026-01-01', 'utc')).toEqual({
      kind: 'custom',
      from: '2026-01-01',
      to: '2026-01-01',
      bucket: 'hour',
      timezone: 'utc',
    });
  });

  it('repairs a state assembled from untrusted parts', () => {
    const hostile = {
      kind: 'preset',
      preset: 'forever',
      bucket: 'minute',
      timezone: 'mars',
    } as unknown as DateRangeState;
    expect(normalizeDateRange(hostile)).toEqual(DEFAULT_DATE_RANGE);

    expect(
      normalizeDateRange({
        kind: 'custom',
        from: '2026-05-05',
        to: '2026-05-01',
        bucket: 'day',
        timezone: 'utc',
      }),
    ).toEqual(presetDateRange('24h', 'utc'));
  });
});

describe('resolveTimeRange', () => {
  it('resolves a preset against now, in epoch seconds', () => {
    expect(resolveTimeRange(presetDateRange('7d', 'utc'), NOW_MS)).toEqual({
      from: NOW_S - 7 * SECONDS_PER_DAY,
      to: NOW_S,
      bucket: 'day',
      timezone: 'UTC',
    });
  });

  it('reports the local zone name in local mode', () => {
    expect(
      resolveTimeRange(presetDateRange('24h', 'local'), NOW_MS, 'Europe/Kyiv')
        .timezone,
    ).toBe('Europe/Kyiv');
    expect(
      resolveTimeRange(presetDateRange('24h', 'local'), NOW_MS).timezone,
    ).toBe(browserTimeZone());
  });

  it('reads custom dates as UTC days in UTC mode', () => {
    const range = resolveTimeRange(
      {
        kind: 'custom',
        from: '2026-11-01',
        to: '2026-11-30',
        bucket: 'day',
        timezone: 'utc',
      },
      NOW_MS,
    );
    expect(range.from).toBe(Date.UTC(2026, 10, 1) / 1000);
    // Last second of Nov 30.
    expect(range.to).toBe(Date.UTC(2026, 11, 1) / 1000 - 1);
    expect(range.timezone).toBe('UTC');
  });

  it('reads custom dates as local days in local mode', () => {
    const range = resolveTimeRange(
      {
        kind: 'custom',
        from: '2026-11-01',
        to: '2026-11-30',
        bucket: 'day',
        timezone: 'local',
      },
      NOW_MS,
    );
    expect(range.from).toBe(new Date(2026, 10, 1).getTime() / 1000);
    expect(range.to).toBe(new Date(2026, 11, 1).getTime() / 1000 - 1);
  });

  it('never exceeds the 366-day cap and always validates', () => {
    const states: DateRangeState[] = [
      presetDateRange('90d'),
      {
        kind: 'custom',
        from: '2024-01-01',
        to: '2024-12-31',
        bucket: 'week',
        timezone: 'local',
      },
      {
        kind: 'custom',
        from: '2000-01-01',
        to: '2026-01-01',
        bucket: 'week',
        timezone: 'utc',
      },
      { kind: 'custom', from: 'x', to: 'y', bucket: 'day', timezone: 'utc' },
    ];
    for (const state of states) {
      const range = resolveTimeRange(state, NOW_MS);
      expect(range.to - range.from).toBeLessThanOrEqual(MAX_RANGE_SECONDS);
      expect(range.from).toBeLessThanOrEqual(range.to);
      expect(validateTimeRange(range)).toBeNull();
    }
  });
});

describe('validateTimeRange', () => {
  const base = { from: NOW_S - SECONDS_PER_DAY, to: NOW_S, bucket: 'hour' };

  it('accepts a valid range, including from === to and exactly 366 days', () => {
    expect(validateTimeRange(base)).toBeNull();
    expect(validateTimeRange({ ...base, from: NOW_S })).toBeNull();
    expect(
      validateTimeRange({ ...base, from: NOW_S - MAX_RANGE_SECONDS }),
    ).toBeNull();
  });

  it('rejects from after to', () => {
    expect(validateTimeRange({ ...base, from: NOW_S + 1 })).toBe(
      'from_after_to',
    );
  });

  it('rejects a span over 366 days', () => {
    expect(
      validateTimeRange({ ...base, from: NOW_S - MAX_RANGE_SECONDS - 1 }),
    ).toBe('range_too_long');
  });

  it.each(['minute', 'month', '', 'HOUR'])('rejects bucket %j', (bucket) => {
    expect(validateTimeRange({ ...base, bucket })).toBe('invalid_bucket');
  });

  it.each([Number.NaN, -1, 1.5, Number.POSITIVE_INFINITY])(
    'rejects timestamp %j',
    (value) => {
      expect(validateTimeRange({ ...base, from: value })).toBe(
        'invalid_timestamp',
      );
    },
  );
});

describe('formatTimestamp', () => {
  it('formats in UTC regardless of the local zone', () => {
    const text = formatTimestamp(NOW_S, 'utc', 'datetime', 'en-US');
    expect(text).toContain('Dec 02, 2026');
    expect(text).toContain('10:30');
    expect(text).toContain('UTC');
    expect(formatTimestamp(NOW_S, 'utc', 'date', 'en-US')).toBe('Dec 02, 2026');
  });

  it('formats in the local zone in local mode', () => {
    const expected = new Intl.DateTimeFormat('en-US', {
      year: 'numeric',
      month: 'short',
      day: '2-digit',
    }).format(new Date(NOW_MS));
    expect(formatTimestamp(NOW_S, 'local', 'date', 'en-US')).toBe(expected);
  });

  it('returns an empty string for a non-finite value', () => {
    expect(formatTimestamp(Number.NaN, 'utc')).toBe('');
  });
});

describe('the 4,000,000,000 s cap on from / to', () => {
  it('ends the calendar two days short of the cap', () => {
    expect(MAX_EPOCH_SECONDS).toBe(4_000_000_000);
    expect(MAX_ISO_DATE).toBe('2096-09-30');
    expect(isIsoDate(MAX_ISO_DATE)).toBe(true);
    expect(isIsoDate('2096-10-01')).toBe(false);
    expect(isIsoDate('2100-01-01')).toBe(false);
    expect(isIsoDate('9999-12-31')).toBe(false);
  });

  it('treats a custom range naming a later day as malformed', () => {
    expect(customDateRange('2096-09-01', '2096-10-01')).toBeUndefined();
    expect(customDateRange('9999-01-01', '9999-12-31', 'utc')).toBeUndefined();
    expect(customDateRange('2096-09-01', MAX_ISO_DATE, 'utc')).toMatchObject({
      from: '2096-09-01',
      to: MAX_ISO_DATE,
    });
    // From the URL: the default preset, keeping the timezone mode.
    expect(parse('?range=custom&from=9999-01-01&to=9999-12-31&tz=utc')).toEqual(
      presetDateRange('24h', 'utc'),
    );
    expect(parse('?range=custom&from=2026-01-01&to=2100-01-01')).toEqual(
      DEFAULT_DATE_RANGE,
    );
  });

  it.each(['utc', 'local'] as const)(
    'resolves the last allowed day below the cap in %s mode',
    (timezone) => {
      const state = customDateRange('2096-09-01', MAX_ISO_DATE, timezone);
      expect(state).toBeDefined();
      const range = resolveTimeRange(state ?? DEFAULT_DATE_RANGE, NOW_MS);
      expect(range.to).toBeLessThanOrEqual(MAX_EPOCH_SECONDS);
      // Even in the zone furthest behind UTC the day ends below the cap.
      expect(
        Date.UTC(2096, 9, 1) / 1000 - 1 + 14 * 3600,
      ).toBeLessThanOrEqual(MAX_EPOCH_SECONDS);
      expect(validateTimeRange(range)).toBeNull();
    },
  );

  it('clamps a preset resolved against an absurd clock', () => {
    for (const nowMs of [
      (MAX_EPOCH_SECONDS + 1) * 1000,
      Date.UTC(9999, 0, 1),
      Number.MAX_SAFE_INTEGER,
    ]) {
      const range = resolveTimeRange(presetDateRange('7d', 'utc'), nowMs);
      expect(range.to).toBe(MAX_EPOCH_SECONDS);
      expect(range.from).toBe(MAX_EPOCH_SECONDS - 7 * SECONDS_PER_DAY);
      expect(validateTimeRange(range)).toBeNull();
    }
    // A clock before the epoch cannot produce a negative or reversed range.
    const early = resolveTimeRange(presetDateRange('24h', 'utc'), -5_000);
    expect(early.from).toBe(0);
    expect(early.to).toBe(0);
    expect(validateTimeRange(early)).toBeNull();
  });

  it('is a rule of validateTimeRange', () => {
    const base = { bucket: 'day' };
    expect(
      validateTimeRange({
        ...base,
        from: MAX_EPOCH_SECONDS - 1,
        to: MAX_EPOCH_SECONDS,
      }),
    ).toBeNull();
    expect(
      validateTimeRange({
        ...base,
        from: MAX_EPOCH_SECONDS,
        to: MAX_EPOCH_SECONDS + 1,
      }),
    ).toBe('invalid_timestamp');
    expect(
      validateTimeRange({
        ...base,
        from: MAX_EPOCH_SECONDS + 1,
        to: MAX_EPOCH_SECONDS + 2,
      }),
    ).toBe('invalid_timestamp');
  });
});
