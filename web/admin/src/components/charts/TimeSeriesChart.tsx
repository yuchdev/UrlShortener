import { useMemo, type ReactNode } from 'react';

import type { TimeBucket, TimezoneMode } from '../../model/analytics';
import {
  formatBucketLabel,
  formatCount,
  type SeriesPoint,
} from '../../model/analyticsOverview';
import { EmptyState } from '../ui/EmptyState';
import { ChartFrame, type ChartTableRow } from './ChartFrame';
import { buildTimeSeriesOption, seriesStyle } from './chartOptions';

/** One line of a {@link TimeSeriesChart}. */
export interface TimeSeries {
  /** Series name, e.g. `Redirects` (application text). */
  label: string;
  /**
   * Points in ascending time order. Series of one chart share their bucket
   * starts; complete sparse data with `fillSeries` first.
   */
  points: readonly SeriesPoint[];
}

/** Props of {@link TimeSeriesChart}. */
export interface TimeSeriesChartProps {
  /** Card heading and accessible name. */
  title: string;
  /** The lines; at most two (one value axis, fixed colour slots). */
  series: readonly TimeSeries[];
  /** Bucket of the points. */
  bucket: TimeBucket;
  /** Display timezone mode of hourly bucket labels. */
  timezone: TimezoneMode;
  /**
   * Heading of the empty state shown when no series has a point or every
   * count is zero (the server zero-fills a range without events).
   */
  emptyTitle?: string;
  /** Text of that empty state. */
  emptyDescription?: string;
  /**
   * Rendered instead of the chart whatever the data, e.g. a "not collected
   * yet" notice.
   */
  unavailable?: ReactNode;
  /** Dims the drawing: it shows an earlier result. */
  dimmed?: boolean;
}

const UTC_BUCKET_NOTE =
  'Day and week buckets are UTC calendar days in either timezone mode.';

/**
 * Line chart of counts per time bucket, with its text alternative (a
 * summary sentence and a data table holding exactly the plotted numbers).
 *
 * A series without a single event (no points, or only zero buckets) is
 * replaced by the empty state: a flat line at zero says nothing a sentence
 * does not say better.
 *
 * The only time-series wrapper around the chart library; pages never
 * import the library. Series are told apart by legend label, line pattern
 * and point shape, not by colour alone.
 */
export function TimeSeriesChart({
  title,
  series,
  bucket,
  timezone,
  emptyTitle = 'No data in this range',
  emptyDescription,
  unavailable,
  dimmed,
}: TimeSeriesChartProps) {
  const view = useMemo(() => {
    const starts = [
      ...new Set(
        series.flatMap((entry) =>
          entry.points.map((point) => point.bucket_start),
        ),
      ),
    ].sort((left, right) => left - right);
    const labels = starts.map((start) =>
      formatBucketLabel(start, bucket, timezone),
    );
    const columns = series.map((entry) => {
      const counts = new Map(
        entry.points.map((point) => [point.bucket_start, point.count]),
      );
      return starts.map((start) => counts.get(start) ?? 0);
    });
    const rows: ChartTableRow[] = starts.map((start, index) => ({
      key: String(start),
      label: labels[index] ?? '',
      values: columns.map((column) => formatCount(column[index] ?? 0)),
    }));
    const summaries = series.map((entry, seriesIndex) => {
      const column = columns[seriesIndex] ?? [];
      const total = column.reduce((sum, value) => sum + value, 0);
      const peak = Math.max(0, ...column);
      const peakLabel = labels[column.indexOf(peak)] ?? '';
      return (
        `${entry.label}: ${formatCount(total)} in total` +
        (total > 0 ? `, peak ${formatCount(peak)} at ${peakLabel}` : '')
      );
    });
    return {
      rows,
      empty: columns.every((column) => column.every((value) => value === 0)),
      option: buildTimeSeriesOption(
        labels,
        series.map((entry, index) => ({
          label: entry.label,
          values: columns[index] ?? [],
        })),
      ),
      description:
        starts.length === 0
          ? ''
          : `${String(starts.length)} ${bucket} ${
              starts.length === 1 ? 'bucket' : 'buckets'
            } from ${labels[0] ?? ''} to ${labels[labels.length - 1] ?? ''}. ${summaries.join('. ')}.`,
    };
  }, [series, bucket, timezone]);

  let placeholder: ReactNode;
  if (unavailable !== undefined) {
    placeholder = unavailable;
  } else if (view.empty) {
    placeholder = (
      <EmptyState title={emptyTitle} description={emptyDescription} />
    );
  }

  return (
    <ChartFrame
      title={title}
      description={view.description}
      option={view.option}
      categoryHeader={bucket === 'hour' ? 'Hour' : 'Bucket (UTC)'}
      valueHeaders={series.map((entry) => entry.label)}
      rows={view.rows}
      legend={series.map((entry, index) => {
        const style = seriesStyle(index);
        return {
          label: entry.label,
          swatchClass: style.swatchClass,
          patternLabel: style.patternLabel,
        };
      })}
      placeholder={placeholder}
      dimmed={dimmed}
      footnote={bucket === 'hour' ? undefined : UTC_BUCKET_NOTE}
    />
  );
}
