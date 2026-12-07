import { describe, expect, it } from 'vitest';

import {
  allowedBuckets,
  customDateRange,
  dateRangeCodec,
  isBucketAllowed,
  MAX_SERIES_POINTS,
  presetDateRange,
  SECONDS_PER_DAY,
} from './analytics';
import {
  describeOverviewRange,
  fillSeries,
  formatBucketLabel,
  formatCompactCount,
  formatCount,
  formatShare,
  isAnalyticsOverview,
  isTrackingCollected,
  NO_VALUE,
  type AnalyticsOverview,
  type OverviewTotals,
} from './analyticsOverview';

const ZERO: OverviewTotals = {
  redirects: 0,
  successful_redirects: 0,
  failed_redirects: 0,
  active_url_pairs: 0,
  unique_visitor_profiles: 0,
  unique_fingerprints: 0,
  unique_ips: 0,
  suspicious_events: 0,
  bot_events: 0,
  tampering_events: 0,
  fingerprint_regeneration_attempts: 0,
};

function overview(
  totals: Partial<OverviewTotals>,
  suspicious: AnalyticsOverview['series']['suspicious'] = [],
): AnalyticsOverview {
  return {
    range: { from: 0, to: SECONDS_PER_DAY, bucket: 'day' },
    totals: { ...ZERO, ...totals },
    series: { redirects: [], suspicious },
  };
}

describe('number formatting (Intl, en-US)', () => {
  it('formats counts in full with thousands separators', () => {
    expect(formatCount(0)).toBe('0');
    expect(formatCount(999)).toBe('999');
    expect(formatCount(1234)).toBe('1,234');
    expect(formatCount(1234567)).toBe('1,234,567');
    expect(formatCount(Number.NaN)).toBe(NO_VALUE);
  });

  it('shortens counts from 10,000 up', () => {
    expect(formatCompactCount(0)).toBe('0');
    expect(formatCompactCount(9999)).toBe('9,999');
    expect(formatCompactCount(10_000)).toBe('10K');
    expect(formatCompactCount(12_345)).toBe('12.3K');
    expect(formatCompactCount(1_234_567)).toBe('1.2M');
    expect(formatCompactCount(3_400_000_000)).toBe('3.4B');
    expect(formatCompactCount(Number.POSITIVE_INFINITY)).toBe(NO_VALUE);
  });

  it('formats shares as percentages with at most one decimal', () => {
    expect(formatShare(985, 1000)).toBe('98.5%');
    expect(formatShare(1, 3)).toBe('33.3%');
    expect(formatShare(0, 10)).toBe('0%');
    expect(formatShare(10, 10)).toBe('100%');
  });

  it('has no share of nothing', () => {
    expect(formatShare(0, 0)).toBe(NO_VALUE);
    expect(formatShare(Number.NaN, 5)).toBe(NO_VALUE);
  });
});

describe('the "not collected yet" rule', () => {
  it('treats an empty range as ordinary zeros', () => {
    expect(isTrackingCollected(overview({}))).toBe(true);
  });

  it('flags tracking totals that are all zero while redirects exist', () => {
    expect(isTrackingCollected(overview({ redirects: 12 }))).toBe(false);
  });

  it.each([
    'unique_visitor_profiles',
    'unique_fingerprints',
    'unique_ips',
    'suspicious_events',
    'bot_events',
    'tampering_events',
    'fingerprint_regeneration_attempts',
  ] as const)('takes a non-zero %s as proof of collection', (key) => {
    expect(isTrackingCollected(overview({ redirects: 12, [key]: 1 }))).toBe(
      true,
    );
  });

  it('takes a suspicious event in the series as proof of collection', () => {
    expect(
      isTrackingCollected(
        overview({ redirects: 12 }, [{ bucket_start: 0, count: 2 }]),
      ),
    ).toBe(true);
    expect(
      isTrackingCollected(
        overview({ redirects: 12 }, [{ bucket_start: 0, count: 0 }]),
      ),
    ).toBe(false);
  });
});

describe('the "not collected yet" rule with an explicit tracking.available', () => {
  const withTracking = (
    available: boolean,
    totals: Partial<OverviewTotals>,
    suspicious: AnalyticsOverview['series']['suspicious'] = [],
  ): AnalyticsOverview => ({
    ...overview(totals, suspicious),
    tracking: { available },
  });

  it('false means not collected, whatever the numbers say', () => {
    // The inference alone would call each of these "collected".
    expect(isTrackingCollected(withTracking(false, {}))).toBe(false);
    expect(
      isTrackingCollected(withTracking(false, { redirects: 12, unique_ips: 3 })),
    ).toBe(false);
    expect(
      isTrackingCollected(
        withTracking(false, { redirects: 12 }, [{ bucket_start: 0, count: 2 }]),
      ),
    ).toBe(false);
  });

  it('true means measured: zeros next to redirects are real zeros', () => {
    // The inference alone would call this "not collected".
    expect(isTrackingCollected(withTracking(true, { redirects: 12 }))).toBe(
      true,
    );
    expect(isTrackingCollected(withTracking(true, {}))).toBe(true);
  });

  it('falls back to the inference only when the field is absent', () => {
    const absent = overview({ redirects: 12 });
    expect('tracking' in absent).toBe(false);
    expect(isTrackingCollected(absent)).toBe(false);
    expect(isTrackingCollected(overview({ redirects: 12, bot_events: 1 }))).toBe(
      true,
    );
  });
});

describe('isAnalyticsOverview (structural check, every build)', () => {
  const good = (): Record<string, unknown> => ({
    range: { from: 100, to: 200, bucket: 'day' },
    totals: { ...ZERO, redirects: 3 },
    series: {
      redirects: [{ bucket_start: 0, count: 3 }],
      suspicious: [],
    },
  });
  /** A deep copy of the good body with one path replaced (or removed). */
  const mutated = (path: string[], value?: unknown): unknown => {
    const body = structuredClone(good());
    let node = body;
    for (const key of path.slice(0, -1)) {
      node = node[key] as Record<string, unknown>;
    }
    const last = path[path.length - 1] ?? '';
    if (value === undefined) {
      Reflect.deleteProperty(node, last);
    } else {
      node[last] = value;
    }
    return body;
  };

  it('accepts what the server sends, with tracking absent, false or true', () => {
    expect(isAnalyticsOverview(good())).toBe(true);
    expect(
      isAnalyticsOverview({ ...good(), tracking: { available: false } }),
    ).toBe(true);
    expect(
      isAnalyticsOverview({ ...good(), tracking: { available: true } }),
    ).toBe(true);
    // Unknown keys are tolerated at every level.
    expect(
      isAnalyticsOverview({
        ...good(),
        extra: 1,
        tracking: { available: true, since: 5 },
      }),
    ).toBe(true);
    expect(
      isAnalyticsOverview(mutated(['series', 'redirects'], [])),
    ).toBe(true);
  });

  it('refuses a range the server could not have applied', () => {
    // from / to echo the request, which is capped at 4,000,000,000.
    expect(isAnalyticsOverview(mutated(['range', 'to'], 4_000_000_000))).toBe(
      true,
    );
    expect(isAnalyticsOverview(mutated(['range', 'to'], 4_000_000_001))).toBe(
      false,
    );
    expect(
      isAnalyticsOverview(mutated(['range', 'from'], 253_402_300_799)),
    ).toBe(false);
  });

  it.each([null, undefined, 0, 'text', [], true])(
    'refuses a non-object body: %j',
    (body) => {
      expect(isAnalyticsOverview(body)).toBe(false);
    },
  );

  it.each([
    [['range']],
    [['totals']],
    [['series']],
    [['range', 'from']],
    [['range', 'to']],
    [['range', 'bucket']],
    [['totals', 'redirects']],
    [['totals', 'active_url_pairs']],
    [['totals', 'fingerprint_regeneration_attempts']],
    [['series', 'redirects']],
    [['series', 'suspicious']],
  ])('refuses a body without %j', (path) => {
    expect(isAnalyticsOverview(mutated(path))).toBe(false);
  });

  it.each([
    [['range'], []],
    [['range', 'from'], '100'],
    [['range', 'to'], -1],
    [['range', 'to'], 1.5],
    [['range', 'bucket'], 'minute'],
    [['range', 'bucket'], 'toString'],
    [['totals'], null],
    [['totals', 'redirects'], null],
    [['totals', 'redirects'], '3'],
    [['totals', 'redirects'], -3],
    [['totals', 'redirects'], 2.5],
    [['totals', 'unique_ips'], Number.NaN],
    [['totals', 'unique_ips'], Number.POSITIVE_INFINITY],
    [['series'], []],
    [['series', 'redirects'], {}],
    [['series', 'redirects'], null],
    [['series', 'suspicious'], 'none'],
    [['series', 'redirects'], [null]],
    [['series', 'redirects'], [[0, 3]]],
    [['series', 'redirects'], [{ bucket_start: 0 }]],
    [['series', 'redirects'], [{ bucket_start: '0', count: 3 }]],
    [['series', 'redirects'], [{ bucket_start: 0.5, count: 3 }]],
    [['series', 'redirects'], [{ bucket_start: 0, count: -1 }]],
    [['series', 'suspicious'], [{ bucket_start: 0, count: 1.5 }]],
    [['tracking'], null],
    [['tracking'], true],
    [['tracking'], {}],
    [['tracking'], { available: 'no' }],
    [['tracking'], { available: 0 }],
  ])('refuses %j = %j', (path, value) => {
    expect(isAnalyticsOverview(mutated(path, value))).toBe(false);
  });

  it('never throws on hostile shapes', () => {
    const cyclic: Record<string, unknown> = {};
    cyclic.range = cyclic;
    expect(isAnalyticsOverview(cyclic)).toBe(false);
    expect(isAnalyticsOverview(Object.create(null))).toBe(false);
  });
});

describe('fillSeries', () => {
  const DAY = SECONDS_PER_DAY;

  it.each([
    ['hour', 3600, 1_796_170_723, 1_796_181_523],
    ['day', DAY, 1_795_576_723, 1_796_181_523],
    // Weeks on the epoch grid (Thursdays), as the server buckets them.
    ['week', 7 * DAY, 1_793_589_523, 1_796_181_523],
  ] as const)(
    'is the identity on a series the server already zero-filled (%s)',
    (bucket, step, from, to) => {
      const served = [];
      for (
        let start = Math.floor(from / step) * step, index = 0;
        start <= to;
        start += step, index += 1
      ) {
        served.push({ bucket_start: start, count: index % 3 === 0 ? 0 : index });
      }
      expect(served.length).toBeGreaterThan(3);
      expect(fillSeries(served, { from, to, bucket })).toEqual(served);
      // Also when nothing happened at all: all zeros stay as they are.
      const zeros = served.map((point) => ({ ...point, count: 0 }));
      expect(fillSeries(zeros, { from, to, bucket })).toEqual(zeros);
    },
  );

  it('leaves an empty series empty', () => {
    expect(fillSeries([], { from: 0, to: 10 * DAY, bucket: 'day' })).toEqual(
      [],
    );
  });

  it('adds zero buckets across the range and sorts', () => {
    const filled = fillSeries(
      [
        { bucket_start: 3 * DAY, count: 7 },
        { bucket_start: DAY, count: 5 },
      ],
      { from: DAY + 100, to: 4 * DAY + 50, bucket: 'day' },
    );
    expect(filled).toEqual([
      { bucket_start: DAY, count: 5 },
      { bucket_start: 2 * DAY, count: 0 },
      { bucket_start: 3 * DAY, count: 7 },
      { bucket_start: 4 * DAY, count: 0 },
    ]);
  });

  it('fills hourly buckets', () => {
    const filled = fillSeries([{ bucket_start: 7200, count: 1 }], {
      from: 3600,
      to: 3 * 3600 + 5,
      bucket: 'hour',
    });
    expect(filled.map((point) => point.count)).toEqual([0, 1, 0]);
  });

  it('takes the week phase from the points', () => {
    const week = 7 * DAY;
    // Weeks starting on a Monday - not what today's server sends (its weeks
    // sit on the epoch grid, phase 0), but a phase the client must not
    // "correct" if a backend ever buckets that way.
    const phase = 4 * DAY;
    const filled = fillSeries(
      [
        { bucket_start: phase, count: 1 },
        { bucket_start: phase + 2 * week, count: 3 },
      ],
      { from: phase + DAY, to: phase + 2 * week + DAY, bucket: 'week' },
    );
    expect(filled).toEqual([
      { bucket_start: phase, count: 1 },
      { bucket_start: phase + week, count: 0 },
      { bucket_start: phase + 2 * week, count: 3 },
    ]);
  });

  it('returns points unchanged when one is off the bucket grid', () => {
    const points = [
      { bucket_start: DAY + 1, count: 1 },
      { bucket_start: 3 * DAY, count: 2 },
    ];
    expect(fillSeries(points, { from: 0, to: 5 * DAY, bucket: 'day' })).toEqual(
      points,
    );
  });

  it('does not expand a range holding too many buckets', () => {
    const points = [{ bucket_start: 3600, count: 1 }];
    expect(
      fillSeries(points, { from: 0, to: 90 * DAY, bucket: 'hour' }),
    ).toEqual(points);
  });
});

describe('bucket labels and range description', () => {
  // 2026-03-03T14:00:00Z
  const INSTANT = Date.UTC(2026, 2, 3, 14) / 1000;
  const MIDNIGHT = Date.UTC(2026, 2, 3) / 1000;

  it('labels an hourly bucket as an instant in the display timezone', () => {
    expect(formatBucketLabel(INSTANT, 'hour', 'utc')).toMatch(
      /Mar 03, 2026, 14:00 UTC/,
    );
  });

  it('labels day and week buckets with their UTC date in either mode', () => {
    for (const mode of ['utc', 'local'] as const) {
      expect(formatBucketLabel(MIDNIGHT, 'day', mode)).toBe('Mar 03, 2026');
      expect(formatBucketLabel(MIDNIGHT, 'week', mode)).toBe(
        'Week of Mar 03, 2026',
      );
    }
  });

  it('describes the range a result covers', () => {
    const text = describeOverviewRange(
      { from: MIDNIGHT, to: INSTANT, bucket: 'hour' },
      'utc',
    );
    expect(text).toContain('Mar 03, 2026, 00:00 UTC');
    expect(text).toContain('Mar 03, 2026, 14:00 UTC');
    expect(text).toContain('hourly buckets');
  });
});

describe('bucket constraint (at most 744 points per series)', () => {
  it('allows hour up to 31 days, day and week always', () => {
    expect(MAX_SERIES_POINTS).toBe(744);
    expect(isBucketAllowed('hour', 31 * SECONDS_PER_DAY)).toBe(true);
    expect(isBucketAllowed('hour', 32 * SECONDS_PER_DAY)).toBe(false);
    expect(isBucketAllowed('day', 366 * SECONDS_PER_DAY)).toBe(true);
    expect(isBucketAllowed('week', SECONDS_PER_DAY)).toBe(true);
  });

  it('lists the buckets a selection may use', () => {
    expect(allowedBuckets(presetDateRange('24h'))).toEqual([
      'hour',
      'day',
      'week',
    ]);
    expect(allowedBuckets(presetDateRange('30d'))).toEqual([
      'hour',
      'day',
      'week',
    ]);
    expect(allowedBuckets(presetDateRange('90d'))).toEqual(['day', 'week']);
    const custom = customDateRange('2026-01-01', '2026-02-01', 'utc');
    expect(custom).toBeDefined();
    if (custom !== undefined) {
      expect(allowedBuckets(custom)).toEqual(['day', 'week']);
    }
  });

  it('replaces a disallowed bucket by the default of the span', () => {
    expect(presetDateRange('90d', 'local', 'hour').bucket).toBe('day');
    expect(presetDateRange('30d', 'local', 'hour').bucket).toBe('hour');
    expect(
      customDateRange('2026-01-01', '2026-12-31', 'utc', 'hour')?.bucket,
    ).toBe('week');
    expect(
      dateRangeCodec.parse({ range: '90d', bucket: 'hour' }).bucket,
    ).toBe('day');
    expect(
      dateRangeCodec.serialize({
        kind: 'preset',
        preset: '90d',
        bucket: 'hour',
        timezone: 'local',
      }),
    ).toEqual({ range: '90d' });
  });
});
