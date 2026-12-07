import { useMemo, type ReactNode } from 'react';

import { formatCount } from '../../model/analyticsOverview';
import { EmptyState } from '../ui/EmptyState';
import { ChartFrame, type ChartTableRow } from './ChartFrame';
import { buildBarListOption } from './chartOptions';

/** One entry of a ranked list. */
export interface TopListItem {
  /**
   * What is ranked: a slug, a domain, a referrer. Untrusted server text; it
   * is only ever rendered as text.
   */
  label: string;
  /** Its count. */
  count: number;
}

/** Most entries a {@link TopListCard} draws. */
export const TOP_LIST_LIMIT = 10;

/** Props of {@link TopListCard}. */
export interface TopListCardProps {
  /** Card heading and accessible name. */
  title: string;
  /** Header of the label column, e.g. `Referrer`. */
  labelHeader: string;
  /** Header of the count column, e.g. `Redirects`. */
  valueHeader: string;
  /** Entries, best first; the first {@link TOP_LIST_LIMIT} are shown. */
  items: readonly TopListItem[];
  /** Heading of the empty state shown without entries. */
  emptyTitle?: string;
  /** Text of that empty state. */
  emptyDescription?: string;
  /** Rendered instead of the list whatever the data. */
  unavailable?: ReactNode;
  /** Dims the drawing: it shows an earlier result. */
  dimmed?: boolean;
}

/**
 * Ranked "top N" list as a horizontal bar chart with its text alternative
 * (a data table holding the full labels and the same counts).
 *
 * The only breakdown wrapper around the chart library. Labels are drawn on
 * the canvas as plain text, shortened; the table and the hover read-out
 * carry the full value.
 */
export function TopListCard({
  title,
  labelHeader,
  valueHeader,
  items,
  emptyTitle = 'Nothing to rank yet',
  emptyDescription,
  unavailable,
  dimmed,
}: TopListCardProps) {
  const view = useMemo(() => {
    const shown = items.slice(0, TOP_LIST_LIMIT);
    const rows: ChartTableRow[] = shown.map((item, index) => ({
      key: `${String(index)}:${item.label}`,
      label: item.label,
      values: [formatCount(item.count)],
    }));
    return {
      rows,
      option: buildBarListOption(
        shown.map((item) => item.label),
        shown.map((item) => item.count),
      ),
    };
  }, [items]);

  let placeholder: ReactNode;
  if (unavailable !== undefined) {
    placeholder = unavailable;
  } else if (view.rows.length === 0) {
    placeholder = (
      <EmptyState title={emptyTitle} description={emptyDescription} />
    );
  }

  return (
    <ChartFrame
      title={title}
      description={`Top ${String(view.rows.length)} by ${valueHeader.toLowerCase()}, highest first.`}
      option={view.option}
      categoryAxis="y"
      height={view.rows.length > 5 ? 'lg' : 'md'}
      categoryHeader={labelHeader}
      valueHeaders={[valueHeader]}
      rows={view.rows}
      placeholder={placeholder}
      dimmed={dimmed}
    />
  );
}
