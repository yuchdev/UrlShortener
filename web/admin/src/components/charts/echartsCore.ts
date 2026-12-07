import { BarChart, LineChart } from 'echarts/charts';
import { GridComponent } from 'echarts/components';
import {
  init,
  // Not a React hook: renamed so the hooks lint rule does not take it for one.
  use as registerModules,
  type EChartsCoreOption,
} from 'echarts/core';
import { CanvasRenderer } from 'echarts/renderers';

/**
 * The one module that loads Apache ECharts. It is reached only through the
 * lazily imported `EChartsCanvas`, so the library lives in its own chunk.
 *
 * Content-Security-Policy (`script-src 'self'; style-src 'self'`, no
 * `unsafe-inline`, no `unsafe-eval`):
 *  - only the canvas renderer is registered: it draws into a `<canvas>` and
 *    sizes its own elements through the CSSOM (`element.style`), which the
 *    policy does not restrict;
 *  - the tooltip, legend, toolbox and data-view components are **not**
 *    registered. The stock tooltip builds HTML with inline `style`
 *    attributes via `innerHTML`, which `style-src 'self'` blocks; hover
 *    read-outs and legends are React elements instead (`ChartFrame`);
 *  - the registered modules contain no `eval` / `new Function` (the only
 *    one in the package is the GeoJSON fallback parser of the map
 *    coordinate system, which is not imported).
 *
 * Do not register further components here without re-checking them against
 * the policy.
 */
registerModules([LineChart, BarChart, GridComponent, CanvasRenderer]);

/** An ECharts option object; build it with `chartOptions.ts`. */
export type ChartOption = EChartsCoreOption;

/** The axis that holds the categories of a chart. */
export type CategoryAxis = 'x' | 'y';

/** The part of a chart instance the console uses. */
export interface ChartInstance {
  /**
   * Replaces the whole option of the existing instance.
   *
   * @param option The new option.
   */
  setOption: (option: ChartOption) => void;
  /** Re-measures the host element and redraws. */
  resize: () => void;
  /** Releases the instance and its canvas. Call exactly once. */
  dispose: () => void;
  /**
   * Subscribes to pointer movement over the plot.
   *
   * @param handler Called with the index of the category under the pointer,
   *   or `null` when the pointer is outside the plot area or has left the
   *   chart.
   * @param axis The axis that holds the categories.
   */
  onCategoryHover: (
    handler: (index: number | null) => void,
    axis: CategoryAxis,
  ) => void;
}

/**
 * Creates a chart in a host element.
 *
 * @param host A sized, attached element; the chart fills it.
 * @returns The instance. The caller owns it and must `dispose` it.
 */
export function initChart(host: HTMLElement): ChartInstance {
  const chart = init(host, null, { renderer: 'canvas' });
  return {
    setOption: (option) => {
      chart.setOption(option, { notMerge: true });
    },
    resize: () => {
      chart.resize();
    },
    dispose: () => {
      chart.dispose();
    },
    onCategoryHover: (handler, axis) => {
      const zr = chart.getZr();
      zr.on('mousemove', (event) => {
        const point = [event.offsetX, event.offsetY];
        if (!chart.containPixel({ gridIndex: 0 }, point)) {
          handler(null);
          return;
        }
        const value: unknown = chart.convertFromPixel({ gridIndex: 0 }, point);
        const index = Array.isArray(value)
          ? Number(value[axis === 'x' ? 0 : 1])
          : Number.NaN;
        handler(Number.isFinite(index) ? Math.round(index) : null);
      });
      zr.on('globalout', () => {
        handler(null);
      });
    },
  };
}
