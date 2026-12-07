import { render, screen, waitFor, within } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { fakeCharts } from '../../test/fakeECharts';
import { TimeSeriesChart } from './TimeSeriesChart';

/**
 * `TimeSeriesChart` against series shaped like the real
 * `analytics.overview` answer: zero-filled by the server, so "nothing
 * happened" arrives as a row of zeros, not as an empty array. (Anatomy,
 * hover read-out and the two-series legend are covered in
 * `charts.test.tsx`.)
 */

const DAY = 86_400;
const MAR_1 = Date.UTC(2026, 2, 1) / 1000;

function zeros(count: number) {
  return Array.from({ length: count }, (_, index) => ({
    bucket_start: MAR_1 + index * DAY,
    count: 0,
  }));
}

describe('TimeSeriesChart: a range without events', () => {
  it('shows the empty state, and loads no chart, for a zero-filled series', () => {
    render(
      <TimeSeriesChart
        title="Redirects over time"
        series={[{ label: 'Redirects', points: zeros(11) }]}
        bucket="day"
        timezone="utc"
        emptyTitle="No redirects in this range"
        emptyDescription="Redirects appear here as short links are used."
      />,
    );
    expect(screen.getByText('No redirects in this range')).toBeInTheDocument();
    expect(
      screen.getByText('Redirects appear here as short links are used.'),
    ).toBeInTheDocument();
    expect(screen.queryByRole('figure')).not.toBeInTheDocument();
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(fakeCharts.all).toHaveLength(0);
  });

  it('needs every series to be all zero', async () => {
    render(
      <TimeSeriesChart
        title="Traffic"
        series={[
          { label: 'Redirects', points: zeros(3) },
          {
            label: 'Suspicious events',
            points: [{ bucket_start: MAR_1 + DAY, count: 2 }],
          },
        ]}
        bucket="day"
        timezone="utc"
        emptyTitle="Nothing"
      />,
    );
    const figure = screen.getByRole('figure', { name: 'Traffic' });
    expect(screen.queryByText('Nothing')).not.toBeInTheDocument();
    expect(within(figure).getAllByRole('row')).toHaveLength(4);
    await waitFor(() => {
      expect(fakeCharts.optionIn(figure)).toMatchObject({
        series: [{ data: [0, 0, 0] }, { data: [0, 2, 0] }],
      });
    });
  });

  it('draws a single event among zero buckets', async () => {
    const points = zeros(4);
    points[2] = { bucket_start: MAR_1 + 2 * DAY, count: 1 };
    render(
      <TimeSeriesChart
        title="Redirects over time"
        series={[{ label: 'Redirects', points }]}
        bucket="day"
        timezone="utc"
      />,
    );
    const figure = screen.getByRole('figure', { name: 'Redirects over time' });
    expect(figure).toHaveAccessibleDescription(
      '4 day buckets from Mar 01, 2026 to Mar 04, 2026. ' +
        'Redirects: 1 in total, peak 1 at Mar 03, 2026.',
    );
    await waitFor(() => {
      expect(fakeCharts.optionIn(figure)).toMatchObject({
        series: [{ data: [0, 0, 1, 0] }],
      });
    });
  });

  it('prefers the unavailable notice to the empty state', () => {
    render(
      <TimeSeriesChart
        title="Suspicious events over time"
        series={[{ label: 'Suspicious events', points: [] }]}
        bucket="day"
        timezone="utc"
        emptyTitle="No suspicious events in this range"
        unavailable={<p>Not collected yet</p>}
      />,
    );
    expect(screen.getByText('Not collected yet')).toBeInTheDocument();
    expect(
      screen.queryByText('No suspicious events in this range'),
    ).not.toBeInTheDocument();
  });
});
