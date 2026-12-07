import { act, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import { fakeCharts } from '../../test/fakeECharts';
import { BAR_LABEL_MAX_CHARS, truncateLabel } from './chartOptions';
import EChartsCanvas from './EChartsCanvas';
import { TimeSeriesChart } from './TimeSeriesChart';
import { TopListCard } from './TopListCard';

const DAY = 86_400;
const MAR_1 = Date.UTC(2026, 2, 1) / 1000;

const POINTS = [
  { bucket_start: MAR_1, count: 1200 },
  { bucket_start: MAR_1 + DAY, count: 0 },
  { bucket_start: MAR_1 + 2 * DAY, count: 34567 },
];

/** Cell texts of a rendered table, row by row (header row first). */
function tableCells(table: HTMLElement): string[][] {
  return within(table)
    .getAllByRole('row')
    .map((row) =>
      Array.from(row.querySelectorAll('th,td'), (cell) => cell.textContent),
    );
}

async function chartOf(figure: HTMLElement) {
  await waitFor(() => {
    expect(fakeCharts.chartIn(figure)?.options.length).toBeGreaterThan(0);
  });
  const chart = fakeCharts.chartIn(figure);
  if (chart === undefined) {
    throw new Error('no chart');
  }
  return chart;
}

function lastOption(chart: { options: unknown[] }): Record<string, unknown> {
  return chart.options[chart.options.length - 1] as Record<string, unknown>;
}

describe('EChartsCanvas', () => {
  it('creates one instance, updates it in place, resizes and disposes', () => {
    const first = { series: [{ type: 'line', data: [1] }] };
    const second = { series: [{ type: 'line', data: [2] }] };
    const view = render(<EChartsCanvas option={first} />);
    expect(fakeCharts.all).toHaveLength(1);
    const chart = fakeCharts.all[0];
    expect(chart?.options).toEqual([{ ...first, animation: true }]);
    expect(chart?.axis).toBe('x');

    view.rerender(<EChartsCanvas option={second} />);
    expect(fakeCharts.all).toHaveLength(1);
    expect(chart?.options).toHaveLength(2);
    expect(chart?.options[1]).toEqual({ ...second, animation: true });

    // Same option object: nothing is redrawn.
    view.rerender(<EChartsCanvas option={second} />);
    expect(chart?.options).toHaveLength(2);

    act(() => {
      fakeCharts.resize();
    });
    expect(chart?.resizes).toBe(1);

    expect(chart?.disposed).toBe(false);
    view.unmount();
    expect(chart?.disposed).toBe(true);
    // The observer went with it.
    fakeCharts.resize();
    expect(chart?.resizes).toBe(1);
  });

  it('replaces the instance when the category axis changes, leaking nothing', () => {
    const option = { series: [{ type: 'bar', data: [1] }] };
    const onHoverIndex = vi.fn();
    const view = render(
      <EChartsCanvas option={option} onHoverIndex={onHoverIndex} />,
    );
    const first = fakeCharts.all[0];
    expect(first?.axis).toBe('x');
    expect(first?.options).toHaveLength(1);
    expect(fakeCharts.observerCount).toBe(1);

    // Same option object, other axis.
    view.rerender(
      <EChartsCanvas
        option={option}
        categoryAxis="y"
        onHoverIndex={onHoverIndex}
      />,
    );
    expect(fakeCharts.all).toHaveLength(2);
    expect(fakeCharts.live).toHaveLength(1);
    const second = fakeCharts.all[1];
    // The old instance was disposed first and never touched afterwards.
    expect(first?.disposed).toBe(true);
    expect(first?.options).toHaveLength(1);
    expect(first?.callsAfterDispose).toEqual([]);
    // The new one was created before it was drawn into, exactly once.
    expect(second?.disposed).toBe(false);
    expect(second?.axis).toBe('y');
    expect(second?.options).toEqual([{ ...option, animation: true }]);

    // One observer, bound to the new instance.
    expect(fakeCharts.observerCount).toBe(1);
    act(() => {
      fakeCharts.resize();
    });
    expect(first?.resizes).toBe(0);
    expect(second?.resizes).toBe(1);

    // Hover comes from the new instance only.
    act(() => {
      first?.hover(0);
      second?.hover(2);
    });
    expect(onHoverIndex.mock.calls).toEqual([[2]]);

    // Later options go to the new instance.
    const next = { series: [{ type: 'bar', data: [2] }] };
    view.rerender(
      <EChartsCanvas option={next} categoryAxis="y" onHoverIndex={onHoverIndex} />,
    );
    expect(fakeCharts.all).toHaveLength(2);
    expect(second?.options).toHaveLength(2);
    expect(first?.options).toHaveLength(1);

    view.unmount();
    expect(second?.disposed).toBe(true);
    expect(fakeCharts.live).toHaveLength(0);
    expect(fakeCharts.observerCount).toBe(0);
    expect(first?.callsAfterDispose).toEqual([]);
    expect(second?.callsAfterDispose).toEqual([]);
  });

  it('turns animation off under prefers-reduced-motion', () => {
    // jsdom has no matchMedia; install one for this test only.
    const original = Object.getOwnPropertyDescriptor(window, 'matchMedia');
    Object.defineProperty(window, 'matchMedia', {
      configurable: true,
      value: (query: string) => ({
        matches: query === '(prefers-reduced-motion: reduce)',
        media: query,
        addEventListener: () => undefined,
        removeEventListener: () => undefined,
      }),
    });
    try {
      render(<EChartsCanvas option={{ series: [] }} />);
      expect(fakeCharts.all[0]?.options[0]).toMatchObject({
        animation: false,
      });
    } finally {
      if (original === undefined) {
        Reflect.deleteProperty(window, 'matchMedia');
      } else {
        Object.defineProperty(window, 'matchMedia', original);
      }
    }
  });

  it('reports each hovered category once', () => {
    const onHover = vi.fn();
    render(
      <EChartsCanvas
        option={{ series: [] }}
        categoryAxis="y"
        onHoverIndex={onHover}
      />,
    );
    const chart = fakeCharts.all[0];
    expect(chart?.axis).toBe('y');
    chart?.hover(2);
    chart?.hover(2);
    chart?.hover(null);
    expect(onHover.mock.calls).toEqual([[2], [null]]);
  });
});

describe('TimeSeriesChart', () => {
  function renderChart() {
    return render(
      <TimeSeriesChart
        title="Redirects over time"
        series={[{ label: 'Redirects', points: POINTS }]}
        bucket="day"
        timezone="utc"
      />,
    );
  }

  it('has an accessible name, a description and a data table matching the series', async () => {
    renderChart();
    const figure = screen.getByRole('figure', { name: 'Redirects over time' });
    expect(figure).toHaveAccessibleDescription(
      '3 day buckets from Mar 01, 2026 to Mar 03, 2026. ' +
        'Redirects: 35,767 in total, peak 34,567 at Mar 03, 2026.',
    );

    const table = within(figure).getByRole('table', {
      name: 'Redirects over time: data',
    });
    expect(tableCells(table)).toEqual([
      ['Bucket (UTC)', 'Redirects'],
      ['Mar 01, 2026', '1,200'],
      ['Mar 02, 2026', '0'],
      ['Mar 03, 2026', '34,567'],
    ]);

    // The drawing holds exactly the numbers of the table.
    const option = lastOption(await chartOf(figure));
    expect(option).toMatchObject({
      xAxis: { data: ['Mar 01, 2026', 'Mar 02, 2026', 'Mar 03, 2026'] },
      series: [{ type: 'line', name: 'Redirects', data: [1200, 0, 34567] }],
    });
    // The canvas itself is hidden from assistive technology.
    expect(fakeCharts.chartIn(figure)?.host.closest('[aria-hidden="true"]'))
      .not.toBeNull();
  });

  it('keeps the table visually hidden until asked for', async () => {
    const user = userEvent.setup();
    renderChart();
    const table = screen.getByRole('table');
    const toggle = screen.getByRole('button', { name: 'Show data table' });
    expect(toggle).toHaveAttribute('aria-expanded', 'false');
    expect(table.parentElement).toHaveClass('sr-only');

    await user.click(toggle);
    expect(
      screen.getByRole('button', { name: 'Hide data table' }),
    ).toHaveAttribute('aria-expanded', 'true');
    expect(table.parentElement).not.toHaveClass('sr-only');
  });

  it('shows the hovered value as text', async () => {
    renderChart();
    const figure = screen.getByRole('figure');
    const chart = await chartOf(figure);
    const readout = screen.getByTestId('chart-readout');
    expect(readout).toHaveTextContent('Point at the chart to read a value.');

    act(() => {
      chart.hover(2);
    });
    expect(readout).toHaveTextContent('34,567 Mar 03, 2026');
    act(() => {
      chart.hover(null);
    });
    expect(readout).toHaveTextContent('Point at the chart to read a value.');
  });

  it('never configures an HTML-rendering ECharts feature', async () => {
    renderChart();
    const option = lastOption(await chartOf(screen.getByRole('figure')));
    expect(option).not.toHaveProperty('tooltip');
    expect(option).not.toHaveProperty('legend');
    expect(option).not.toHaveProperty('toolbox');
    expect(JSON.stringify(option)).not.toContain('"rich"');
  });

  it('tells two series apart by label and pattern, not colour alone', async () => {
    render(
      <TimeSeriesChart
        title="Traffic"
        series={[
          { label: 'Redirects', points: POINTS },
          {
            label: 'Suspicious events',
            points: [{ bucket_start: MAR_1 + DAY, count: 4 }],
          },
        ]}
        bucket="day"
        timezone="utc"
      />,
    );
    const legend = screen.getByRole('list', { name: 'Legend' });
    expect(
      within(legend)
        .getAllByRole('listitem')
        .map((item) => item.textContent),
    ).toEqual(['Redirects(solid line)', 'Suspicious events(dashed line)']);

    const figure = screen.getByRole('figure', { name: 'Traffic' });
    expect(tableCells(within(figure).getByRole('table'))).toEqual([
      ['Bucket (UTC)', 'Redirects', 'Suspicious events'],
      ['Mar 01, 2026', '1,200', '0'],
      ['Mar 02, 2026', '0', '4'],
      ['Mar 03, 2026', '34,567', '0'],
    ]);
    const option = lastOption(await chartOf(figure));
    expect(option).toMatchObject({
      series: [
        { lineStyle: { type: 'solid' }, symbol: 'circle' },
        { lineStyle: { type: 'dashed' }, symbol: 'rect', data: [0, 4, 0] },
      ],
    });
  });

  it('labels hourly buckets in the display timezone', () => {
    render(
      <TimeSeriesChart
        title="Hourly"
        series={[
          { label: 'Redirects', points: [{ bucket_start: MAR_1, count: 1 }] },
        ]}
        bucket="hour"
        timezone="utc"
      />,
    );
    expect(tableCells(screen.getByRole('table'))).toEqual([
      ['Hour', 'Redirects'],
      ['Mar 01, 2026, 00:00 UTC', '1'],
    ]);
  });

  it('shows an empty state, and loads no chart, without points', () => {
    render(
      <TimeSeriesChart
        title="Redirects over time"
        series={[{ label: 'Redirects', points: [] }]}
        bucket="day"
        timezone="utc"
        emptyTitle="No redirects in this range"
      />,
    );
    expect(screen.getByText('No redirects in this range')).toBeInTheDocument();
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
    expect(fakeCharts.all).toHaveLength(0);
  });

  it('shows the unavailable notice instead of data', () => {
    render(
      <TimeSeriesChart
        title="Suspicious events over time"
        series={[{ label: 'Suspicious events', points: POINTS }]}
        bucket="day"
        timezone="utc"
        unavailable={<p>Not collected yet</p>}
      />,
    );
    expect(screen.getByText('Not collected yet')).toBeInTheDocument();
    expect(screen.queryByRole('table')).not.toBeInTheDocument();
  });
});

describe('TopListCard', () => {
  const HOSTILE = '<img src=x onerror=alert(1)>';
  const LONG = `https://referrer.example/${'a'.repeat(80)}`;

  function renderList() {
    return render(
      <TopListCard
        title="Top referrers"
        labelHeader="Referrer"
        valueHeader="Redirects"
        items={[
          { label: HOSTILE, count: 1500 },
          { label: LONG, count: 20 },
          { label: '{a|rich}', count: 3 },
        ]}
      />,
    );
  }

  it('renders server strings as text, in full, with a title', () => {
    const { container } = renderList();
    expect(container.querySelector('img')).toBeNull();
    const table = screen.getByRole('table', { name: 'Top referrers: data' });
    expect(tableCells(table)).toEqual([
      ['Referrer', 'Redirects'],
      [HOSTILE, '1,500'],
      [LONG, '20'],
      ['{a|rich}', '3'],
    ]);
    const header = within(table).getByRole('rowheader', { name: HOSTILE });
    expect(header).toHaveAttribute('title', HOSTILE);
    expect(header).toHaveClass('truncate');
    expect(
      within(table).getByRole('rowheader', { name: LONG }),
    ).toHaveAttribute('title', LONG);
  });

  it('hands labels to the chart as plain axis data, shortened', async () => {
    renderList();
    const figure = screen.getByRole('figure', { name: 'Top referrers' });
    const chart = await chartOf(figure);
    expect(chart.axis).toBe('y');
    const option = lastOption(chart);
    expect(option).toMatchObject({
      yAxis: {
        type: 'category',
        data: [HOSTILE, truncateLabel(LONG), '{a|rich}'],
      },
      series: [{ type: 'bar', data: [1500, 20, 3] }],
    });
    expect(Array.from(truncateLabel(LONG))).toHaveLength(BAR_LABEL_MAX_CHARS);
    expect(option).not.toHaveProperty('tooltip');
    expect(JSON.stringify(option)).not.toContain('"rich"');

    // The read-out shows the full label, as text.
    act(() => {
      chart.hover(0);
    });
    const readout = screen.getByTestId('chart-readout');
    expect(readout).toHaveTextContent(`1,500 ${HOSTILE}`);
    expect(readout.querySelector('img')).toBeNull();
  });

  it('shows at most ten entries', () => {
    render(
      <TopListCard
        title="Top URL pairs"
        labelHeader="Short code"
        valueHeader="Redirects"
        items={Array.from({ length: 14 }, (_, index) => ({
          label: `slug-${String(index)}`,
          count: 100 - index,
        }))}
      />,
    );
    expect(screen.getAllByRole('rowheader')).toHaveLength(10);
    expect(screen.getByRole('figure')).toHaveAccessibleDescription(
      'Top 10 by redirects, highest first.',
    );
  });

  it('shows an empty state without entries', () => {
    render(
      <TopListCard
        title="Top URL pairs"
        labelHeader="Short code"
        valueHeader="Redirects"
        items={[]}
      />,
    );
    expect(screen.getByText('Nothing to rank yet')).toBeInTheDocument();
    expect(fakeCharts.all).toHaveLength(0);
  });
});
