import { formatCompactCount } from '../../model/analyticsOverview';
import type { ChartOption } from './echartsCore';

/**
 * Pure builders of ECharts options. Rules they keep:
 *  - no HTML-interpreting option is used at all (no tooltip, no `rich`
 *    text, no string `formatter` templates); every label is drawn on the
 *    canvas as plain text, so a server-provided string cannot be
 *    interpreted as markup;
 *  - one value axis per chart;
 *  - text wears the neutral text colour, never the series colour.
 */

/** A series slot: the same slot always gets the same colour and pattern. */
export interface SeriesStyle {
  /** Mark colour (>= 3:1 against the white card surface). */
  color: string;
  /** Tailwind background class of the same colour, for legend swatches. */
  swatchClass: string;
  /** Line pattern, so that series do not differ by colour alone. */
  dash: 'solid' | 'dashed';
  /** Point shape, for the same reason. */
  symbol: 'circle' | 'rect';
  /** Pattern name for legends and descriptions. */
  patternLabel: string;
}

/**
 * Series slots in fixed order (sky-700 and orange-700 of the app theme; the
 * pair is validated for colour-vision-deficiency separation and for 3:1
 * contrast against white).
 * A chart with more series than slots is a design error, not a cue to
 * generate colours.
 */
export const SERIES_STYLES: readonly [SeriesStyle, ...SeriesStyle[]] = [
  {
    color: '#0369a1',
    swatchClass: 'bg-sky-700',
    dash: 'solid',
    symbol: 'circle',
    patternLabel: 'solid line',
  },
  {
    color: '#c2410c',
    swatchClass: 'bg-orange-700',
    dash: 'dashed',
    symbol: 'rect',
    patternLabel: 'dashed line',
  },
];

/**
 * The style of a series slot.
 *
 * @param index Zero-based position of the series in its chart.
 * @returns Its slot; positions past the last slot reuse the last one.
 */
export function seriesStyle(index: number): SeriesStyle {
  return (
    SERIES_STYLES[Math.min(index, SERIES_STYLES.length - 1)] ??
    SERIES_STYLES[0]
  );
}

const TEXT_COLOR = '#475569';
const AXIS_COLOR = '#cbd5e1';
const GRID_COLOR = '#e2e8f0';
const POINTER_COLOR = '#64748b';

const GRID = { left: 4, right: 16, top: 16, bottom: 4 };

function formatAxisValue(value: number): string {
  return formatCompactCount(value);
}

/** One line of a time-series chart. */
export interface LineSeriesInput {
  /** Series name (application text, not server text). */
  label: string;
  /** One value per category, in category order. */
  values: readonly number[];
}

/**
 * Option of a line chart over equally spaced time buckets.
 *
 * @param labels One formatted bucket label per category, in time order.
 * @param series The lines; each holds one value per label.
 * @returns The option. A single series gets a light area wash; a series of
 *   one point shows its marker (a line needs two).
 */
export function buildTimeSeriesOption(
  labels: readonly string[],
  series: readonly LineSeriesInput[],
): ChartOption {
  return {
    grid: GRID,
    xAxis: {
      type: 'category',
      data: [...labels],
      boundaryGap: false,
      axisTick: { show: false },
      axisLine: { lineStyle: { color: AXIS_COLOR } },
      axisLabel: { color: TEXT_COLOR, hideOverlap: true },
      axisPointer: {
        show: true,
        type: 'line',
        label: { show: false },
        lineStyle: { color: POINTER_COLOR, type: 'solid', width: 1 },
      },
    },
    yAxis: {
      type: 'value',
      min: 0,
      minInterval: 1,
      axisLabel: { color: TEXT_COLOR, formatter: formatAxisValue },
      splitLine: { lineStyle: { color: GRID_COLOR, type: 'solid' } },
    },
    series: series.map((entry, index) => {
      const style = seriesStyle(index);
      return {
        type: 'line',
        name: entry.label,
        data: [...entry.values],
        symbol: style.symbol,
        symbolSize: 8,
        showSymbol: entry.values.length < 2,
        lineStyle: { color: style.color, width: 2, type: style.dash },
        itemStyle: { color: style.color },
        ...(series.length === 1
          ? { areaStyle: { color: style.color, opacity: 0.1 } }
          : {}),
        emphasis: { disabled: true },
      };
    }),
  };
}

/** Longest category label drawn on a bar chart's axis, in characters. */
export const BAR_LABEL_MAX_CHARS = 28;

/**
 * Shortens a label for the canvas axis. The full value stays available in
 * the data table and the hover read-out.
 *
 * @param label The full label.
 * @returns The label, cut to {@link BAR_LABEL_MAX_CHARS} characters with a
 *   trailing ellipsis when longer.
 */
export function truncateLabel(label: string): string {
  const characters = Array.from(label);
  return characters.length <= BAR_LABEL_MAX_CHARS
    ? label
    : `${characters.slice(0, BAR_LABEL_MAX_CHARS - 1).join('')}…`;
}

/**
 * Option of a horizontal ranked bar chart.
 *
 * @param labels Category labels, best first. They may be server-provided:
 *   they are passed as axis **data** and drawn as plain canvas text.
 * @param values One value per label.
 * @returns The option, with the first label at the top.
 */
export function buildBarListOption(
  labels: readonly string[],
  values: readonly number[],
): ChartOption {
  const style = seriesStyle(0);
  return {
    grid: { ...GRID, right: 56 },
    xAxis: {
      type: 'value',
      min: 0,
      minInterval: 1,
      axisLabel: { color: TEXT_COLOR, formatter: formatAxisValue },
      splitLine: { lineStyle: { color: GRID_COLOR, type: 'solid' } },
    },
    yAxis: {
      type: 'category',
      inverse: true,
      data: labels.map(truncateLabel),
      axisTick: { show: false },
      axisLine: { lineStyle: { color: AXIS_COLOR } },
      axisLabel: { color: TEXT_COLOR },
    },
    series: [
      {
        type: 'bar',
        data: [...values],
        barMaxWidth: 20,
        itemStyle: { color: style.color, borderRadius: [0, 4, 4, 0] },
        label: {
          show: true,
          position: 'right',
          color: TEXT_COLOR,
          formatter: (item: { value?: unknown }) =>
            formatCompactCount(Number(item.value)),
        },
        emphasis: { disabled: true },
      },
    ],
  };
}
