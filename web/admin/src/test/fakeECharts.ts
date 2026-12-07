import type {
  CategoryAxis,
  ChartInstance,
  ChartOption,
} from '../components/charts/echartsCore';

/**
 * Stand-in for `components/charts/echartsCore` in Vitest (jsdom has no
 * canvas). `setupTests.ts` mocks that module with {@link initChart}, so the
 * real `EChartsCanvas` runs against these recording instances and the
 * chart library is never loaded.
 */

/** A chart created through the mocked module. */
export interface FakeChart {
  /** The element the chart was created in. */
  host: HTMLElement;
  /** Every option passed to `setOption`, oldest first. */
  options: ChartOption[];
  /** How often `resize` was called. */
  resizes: number;
  /** Whether `dispose` was called. */
  disposed: boolean;
  /**
   * Calls (`setOption`, `resize`, `onCategoryHover`, a second `dispose`)
   * made after `dispose`; the real library warns or throws on those.
   */
  callsAfterDispose: string[];
  /** The category axis hover was subscribed for. */
  axis: CategoryAxis | null;
  /**
   * Simulates the pointer reaching a category (or leaving the plot).
   * Wrap the call in `act`.
   */
  hover: (index: number | null) => void;
}

let instances: FakeChart[] = [];
let observers: FakeResizeObserver[] = [];

/** Minimal `ResizeObserver` that fires only on {@link fakeCharts.resize}. */
export class FakeResizeObserver {
  /** Observed elements. */
  targets: Element[] = [];
  private readonly callback: () => void;

  constructor(callback: () => void) {
    this.callback = callback;
    observers.push(this);
  }

  observe(target: Element): void {
    this.targets.push(target);
  }

  unobserve(target: Element): void {
    this.targets = this.targets.filter((entry) => entry !== target);
  }

  disconnect(): void {
    this.targets = [];
    observers = observers.filter((entry) => entry !== this);
  }

  /** Reports a size change of the observed elements. */
  fire(): void {
    if (this.targets.length > 0) {
      this.callback();
    }
  }
}

/** Test-facing view of the charts created so far. */
export const fakeCharts = {
  /** Every chart created in this test, oldest first, disposed ones too. */
  get all(): readonly FakeChart[] {
    return instances;
  },
  /** Charts not yet disposed. */
  get live(): readonly FakeChart[] {
    return instances.filter((chart) => !chart.disposed);
  },
  /** The latest option of the live chart inside `container`. */
  optionIn(container: Element): ChartOption | undefined {
    const chart = fakeCharts.live.find((entry) =>
      container.contains(entry.host),
    );
    return chart?.options[chart.options.length - 1];
  },
  /** The live chart inside `container`. */
  chartIn(container: Element): FakeChart | undefined {
    return fakeCharts.live.find((entry) => container.contains(entry.host));
  },
  /** Fires every connected resize observer. Wrap the call in `act`. */
  resize(): void {
    for (const observer of [...observers]) {
      observer.fire();
    }
  },
  /** Resize observers still connected to an element. */
  get observerCount(): number {
    return observers.length;
  },
  /** Forgets everything; called after each test. */
  reset(): void {
    instances = [];
    observers = [];
  },
};

/**
 * Mock of `echartsCore.initChart`.
 *
 * @param host The host element.
 * @returns A recording instance, also listed in {@link fakeCharts}.
 */
export function initChart(host: HTMLElement): ChartInstance {
  let handler: ((index: number | null) => void) | null = null;
  const chart: FakeChart = {
    host,
    options: [],
    resizes: 0,
    disposed: false,
    callsAfterDispose: [],
    axis: null,
    hover: (index) => {
      handler?.(index);
    },
  };
  instances.push(chart);
  const live = (call: string): boolean => {
    if (chart.disposed) {
      chart.callsAfterDispose.push(call);
    }
    return !chart.disposed;
  };
  return {
    setOption: (option) => {
      if (live('setOption')) {
        chart.options.push(option);
      }
    },
    resize: () => {
      if (live('resize')) {
        chart.resizes += 1;
      }
    },
    dispose: () => {
      if (live('dispose')) {
        chart.disposed = true;
        handler = null;
      }
    },
    onCategoryHover: (next, axis) => {
      if (live('onCategoryHover')) {
        handler = next;
        chart.axis = axis;
      }
    },
  };
}
