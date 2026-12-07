import { useEffect, useRef, useSyncExternalStore } from 'react';

import {
  initChart,
  type CategoryAxis,
  type ChartInstance,
  type ChartOption,
} from './echartsCore';

/** Props of {@link EChartsCanvas}. */
export interface EChartsCanvasProps {
  /** The option to draw; a new object replaces the previous drawing. */
  option: ChartOption;
  /** The axis that holds the categories. Defaults to `x`. */
  categoryAxis?: CategoryAxis;
  /**
   * Called when the hovered category changes: its index, or `null` when the
   * pointer leaves the plot.
   */
  onHoverIndex?: (index: number | null) => void;
}

const REDUCED_MOTION_QUERY = '(prefers-reduced-motion: reduce)';

function subscribeReducedMotion(onChange: () => void): () => void {
  if (typeof window.matchMedia !== 'function') {
    return () => undefined;
  }
  const media = window.matchMedia(REDUCED_MOTION_QUERY);
  media.addEventListener('change', onChange);
  return () => {
    media.removeEventListener('change', onChange);
  };
}

function prefersReducedMotion(): boolean {
  return (
    typeof window.matchMedia === 'function' &&
    window.matchMedia(REDUCED_MOTION_QUERY).matches
  );
}

/**
 * The single place an ECharts instance is created. Internal to
 * `components/charts`: pages use `TimeSeriesChart` / `TopListCard`, which
 * load this module lazily.
 *
 * One instance lives as long as the component and its `categoryAxis`: a
 * changed `option` updates it in place, a resized host (`ResizeObserver`)
 * re-measures it, and unmounting disposes it. A changed `categoryAxis`
 * replaces the instance (the hover subscription is per axis): the old one
 * and its observer are released before the new one is created. Animation is off while the operator prefers
 * reduced motion. The canvas is presentation only; the caller supplies the
 * text alternative.
 */
export default function EChartsCanvas({
  option,
  categoryAxis = 'x',
  onHoverIndex,
}: EChartsCanvasProps) {
  const hostRef = useRef<HTMLDivElement>(null);
  const chartRef = useRef<ChartInstance | null>(null);
  const hoverRef = useRef(onHoverIndex);
  const reducedMotion = useSyncExternalStore(
    subscribeReducedMotion,
    prefersReducedMotion,
  );

  useEffect(() => {
    hoverRef.current = onHoverIndex;
  }, [onHoverIndex]);

  useEffect(() => {
    const host = hostRef.current;
    if (host === null) {
      return undefined;
    }
    const chart = initChart(host);
    chartRef.current = chart;
    let hovered: number | null = null;
    chart.onCategoryHover((index) => {
      if (index !== hovered) {
        hovered = index;
        hoverRef.current?.(index);
      }
    }, categoryAxis);
    const observer =
      typeof ResizeObserver === 'undefined'
        ? null
        : new ResizeObserver(() => {
            chart.resize();
          });
    observer?.observe(host);
    return () => {
      observer?.disconnect();
      chartRef.current = null;
      chart.dispose();
    };
  }, [categoryAxis]);

  // Draws into the instance the effect above owns. React runs the effects
  // of one commit in declaration order, and all of their cleanups before
  // any of them: on mount, and again when `categoryAxis` changes, the old
  // instance (if any) is disposed and `chartRef` cleared, then the effect
  // above creates the new instance, and only then does this one run. So
  // `setOption` never reaches a disposed instance, and `categoryAxis` is a
  // dependency here because the re-created instance starts without an
  // option. Do not reorder the two effects.
  useEffect(() => {
    chartRef.current?.setOption({ ...option, animation: !reducedMotion });
  }, [option, reducedMotion, categoryAxis]);

  return <div ref={hostRef} className="h-full w-full" />;
}
