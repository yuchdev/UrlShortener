import { lazy, Suspense, useId, useState, type ReactNode } from 'react';

import { Button } from '../ui/Button';
import { Card } from '../ui/Card';
import { cn } from '../ui/cn';
import type { CategoryAxis, ChartOption } from './echartsCore';

// The chart library is loaded on first use, in its own chunk.
const EChartsCanvas = lazy(() => import('./EChartsCanvas'));

/** One row of a chart's data table. */
export interface ChartTableRow {
  /** Stable React key. */
  key: string;
  /**
   * Row header: the category. It may be server-provided text; it is
   * rendered as text, cut with an ellipsis and repeated in full in `title`.
   */
  label: string;
  /** One formatted value per value column. */
  values: readonly string[];
}

/** One entry of a chart's legend. */
export interface ChartLegendItem {
  /** Series name. */
  label: string;
  /** Tailwind background class of the series colour. */
  swatchClass: string;
  /** How the series is drawn besides its colour, e.g. `dashed line`. */
  patternLabel: string;
}

/** Height of the plot area. Fixed classes: no runtime styles (CSP). */
export type ChartHeight = 'sm' | 'md' | 'lg';

const HEIGHT_CLASS: Readonly<Record<ChartHeight, string>> = {
  sm: 'h-48',
  md: 'h-64',
  lg: 'h-80',
};

/** Props of {@link ChartFrame}. */
export interface ChartFrameProps {
  /** Card heading and accessible name of the figure. */
  title: string;
  /** One-sentence text summary of what the chart shows. */
  description: string;
  /** The drawing. */
  option: ChartOption;
  /** The axis that holds the categories. Defaults to `x`. */
  categoryAxis?: CategoryAxis;
  /** Plot height. Defaults to `md`. */
  height?: ChartHeight;
  /** Header of the category column of the data table. */
  categoryHeader: string;
  /** Headers of the value columns. */
  valueHeaders: readonly string[];
  /** The same numbers as the drawing, one row per category. */
  rows: readonly ChartTableRow[];
  /** Legend; pass it for two or more series. */
  legend?: readonly ChartLegendItem[];
  /**
   * Rendered instead of the drawing and table, e.g. an empty state. The
   * chart library is not loaded then.
   */
  placeholder?: ReactNode;
  /** Dims the drawing: it shows an earlier result. */
  dimmed?: boolean;
  /** Text under the plot, e.g. a note on bucket alignment. */
  footnote?: string;
}

function PlotSkeleton() {
  return (
    <div
      data-testid="chart-skeleton"
      className="h-full w-full animate-pulse rounded-md bg-slate-100 motion-reduce:animate-none"
    />
  );
}

/**
 * Card around one chart: the shared anatomy of every chart in the console.
 *
 * Accessibility: the figure is named by `title` and described by
 * `description`; the canvas is hidden from assistive technology and its
 * numbers are always present as a real table, visually hidden until "Show
 * data table" is pressed. Hovering the plot fills a text read-out (a React
 * element; the chart library renders no HTML), which only repeats what the
 * table holds.
 */
export function ChartFrame({
  title,
  description,
  option,
  categoryAxis = 'x',
  height = 'md',
  categoryHeader,
  valueHeaders,
  rows,
  legend,
  placeholder,
  dimmed = false,
  footnote,
}: ChartFrameProps) {
  const descriptionId = useId();
  const tableId = useId();
  const [tableOpen, setTableOpen] = useState(false);
  const [hovered, setHovered] = useState<number | null>(null);
  const hoveredRow = hovered === null ? undefined : rows[hovered];

  if (placeholder !== undefined) {
    return <Card title={title}>{placeholder}</Card>;
  }

  return (
    <Card
      title={title}
      className="min-w-0"
      actions={
        <Button
          variant="ghost"
          size="sm"
          aria-expanded={tableOpen}
          aria-controls={tableId}
          onClick={() => {
            setTableOpen((open) => !open);
          }}
        >
          {tableOpen ? 'Hide data table' : 'Show data table'}
        </Button>
      }
    >
      <figure
        aria-label={title}
        aria-describedby={descriptionId}
        className="m-0 flex min-w-0 flex-col gap-2"
      >
        <p id={descriptionId} className="text-sm text-slate-600">
          {description}
        </p>
        {legend !== undefined && legend.length > 1 && (
          <ul aria-label="Legend" className="flex flex-wrap gap-x-4 gap-y-1">
            {legend.map((item) => (
              <li
                key={item.label}
                className="flex items-center gap-2 text-sm text-slate-700"
              >
                <span
                  aria-hidden="true"
                  className={cn('h-0.5 w-5 rounded-full', item.swatchClass)}
                />
                {item.label}
                <span className="text-slate-500">({item.patternLabel})</span>
              </li>
            ))}
          </ul>
        )}
        <p
          data-testid="chart-readout"
          aria-hidden="true"
          className="min-h-5 truncate text-sm text-slate-700"
          title={hoveredRow?.label}
        >
          {hoveredRow === undefined ? (
            <span className="text-slate-500">
              Point at the chart to read a value.
            </span>
          ) : (
            <>
              <span className="font-semibold text-slate-900">
                {hoveredRow.values
                  .map((value, index) =>
                    valueHeaders.length > 1
                      ? `${valueHeaders[index] ?? ''} ${value}`
                      : value,
                  )
                  .join(' · ')}
              </span>{' '}
              {hoveredRow.label}
            </>
          )}
        </p>
        <div
          aria-hidden="true"
          data-stale={dimmed ? 'true' : undefined}
          className={cn(
            'w-full min-w-0',
            HEIGHT_CLASS[height],
            dimmed && 'opacity-60',
          )}
        >
          <Suspense fallback={<PlotSkeleton />}>
            <EChartsCanvas
              option={option}
              categoryAxis={categoryAxis}
              onHoverIndex={setHovered}
            />
          </Suspense>
        </div>
        {footnote !== undefined && (
          <p className="text-xs text-slate-600">{footnote}</p>
        )}
        <div
          id={tableId}
          className={
            tableOpen
              ? 'max-h-72 overflow-auto rounded-md border border-slate-200'
              : 'sr-only'
          }
        >
          <table className="w-full table-fixed text-left text-sm">
            <caption className="sr-only">{`${title}: data`}</caption>
            <thead className="sticky top-0 bg-slate-50 text-slate-700">
              <tr>
                <th scope="col" className="px-3 py-2 font-semibold">
                  {categoryHeader}
                </th>
                {valueHeaders.map((header) => (
                  <th
                    key={header}
                    scope="col"
                    className="w-32 px-3 py-2 text-right font-semibold"
                  >
                    {header}
                  </th>
                ))}
              </tr>
            </thead>
            <tbody>
              {rows.map((row) => (
                <tr key={row.key} className="border-t border-slate-100">
                  <th
                    scope="row"
                    title={row.label}
                    className="truncate px-3 py-1.5 font-normal text-slate-800"
                  >
                    {row.label}
                  </th>
                  {row.values.map((value, index) => (
                    <td
                      key={valueHeaders[index] ?? String(index)}
                      className="px-3 py-1.5 text-right text-slate-900 tabular-nums"
                    >
                      {value}
                    </td>
                  ))}
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </figure>
    </Card>
  );
}
