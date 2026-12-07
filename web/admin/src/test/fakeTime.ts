import { act } from '@testing-library/react';
import userEvent, { type UserEvent } from '@testing-library/user-event';
import { vi } from 'vitest';

/** Handle on the fake clock installed by {@link installFakeTime}. */
export interface FakeTime {
  /** A `userEvent` instance that works while the clock is faked. */
  user: UserEvent;
  /**
   * Moves the fake clock forward, running the timers that come due (a
   * debounce, for instance) inside `act`.
   *
   * @param ms Milliseconds of fake time.
   */
  advance: (ms: number) => Promise<void>;
  /**
   * Waits for `assertion` to stop throwing WITHOUT moving the fake clock:
   * between attempts it runs timers that are already due (zero-delay
   * scheduling inside libraries) and yields to the real event loop, so
   * rendering and mocked HTTP proceed while a debounce can never elapse
   * "by waiting". Use it instead of `waitFor` / `findBy*`, which would
   * advance fake time on every poll.
   *
   * It gives up after `timeoutMs` of REAL time (the clock that measures
   * it is not faked), like `waitFor` does - not after a number of
   * event-loop turns, which a loaded machine can burn through before a
   * mocked response or a lazily imported module has arrived. A test that
   * uses it sets `{ timeout: FAKE_TIME_TEST_TIMEOUT_MS }` on itself.
   *
   * @param assertion Throws until the expected state is reached.
   * @param timeoutMs Real milliseconds to keep trying before giving up
   *   with the last error. Defaults to {@link UNTIL_TIMEOUT_MS}.
   */
  until: (assertion: () => void, timeoutMs?: number) => Promise<void>;
}

/**
 * Default real-time budget of ONE {@link FakeTime.until} call: 60 s.
 *
 * Deliberately far above the 5 s that `setupTests.ts` gives Testing
 * Library's `waitFor` / `findBy*`. What `until` waits for is real work -
 * a mocked HTTP round trip, a lazily imported schema module, a React
 * render - and none of it is sped up by the fake clock; on a machine
 * saturated by a concurrent C++ build that work has been seen to take
 * longer than the former 10 s budget (one test file ran for 169 s). The
 * budget only bounds how long a state that never comes is waited for; it
 * does not change what a passing test proves, because `until` never moves
 * the fake clock: a debounce still cannot elapse "by waiting", however
 * long the wait.
 *
 * A test that calls `until` must raise its own timeout to
 * {@link FAKE_TIME_TEST_TIMEOUT_MS}, or the suite's 15 s test timeout
 * would cut the wait short with a bare "test timed out".
 */
export const UNTIL_TIMEOUT_MS = 60_000;

/**
 * Per-test timeout for tests that wait with {@link FakeTime.until}:
 * `it('...', { timeout: FAKE_TIME_TEST_TIMEOUT_MS }, async () => { ... })`.
 * Twice the budget of one `until`, so a state that never comes still
 * fails with the assertion's own message (from `until`) rather than with
 * the runner's timeout, and a slow-but-correct run on a loaded machine has
 * room for the rest of the test.
 */
export const FAKE_TIME_TEST_TIMEOUT_MS = 120_000;

interface JestLike {
  advanceTimersByTime: (ms: number) => void;
}

const globals = globalThis as { jest?: JestLike };

/**
 * Replaces `setTimeout` / `clearTimeout` with a fake clock for the rest of
 * the test (`setupTests.ts` restores real time after each test), so that
 * time-dependent behaviour is driven explicitly and assertions such as "no
 * request was sent after the debounce window" do not depend on how fast
 * the machine is.
 *
 * Only the two timeout functions are faked: microtasks, `setImmediate` and
 * `MessageChannel` (React's scheduler, MSW) keep running for real.
 *
 * Testing Library only cooperates with fake timers it recognises as
 * Jest's, so a minimal `jest` global is provided while the clock is faked;
 * without it every `userEvent` call would wait forever on a faked
 * zero-delay timeout.
 *
 * @returns The controls; see {@link FakeTime}.
 */
export function installFakeTime(): FakeTime {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
  globals.jest = {
    advanceTimersByTime: (ms) => {
      vi.advanceTimersByTime(ms);
    },
  };

  const advance = async (ms: number): Promise<void> => {
    await act(async () => {
      await vi.advanceTimersByTimeAsync(ms);
    });
  };

  const until = async (
    assertion: () => void,
    timeoutMs = UNTIL_TIMEOUT_MS,
  ): Promise<void> => {
    // `performance.now` is not among the faked functions: real time.
    const started = performance.now();
    const deadline = started + timeoutMs;
    for (;;) {
      try {
        assertion();
        return;
      } catch (error) {
        if (performance.now() >= deadline) {
          if (error instanceof Error) {
            // Say that this was the wait giving up, and after how long.
            error.message +=
              `\n(until: still failing after ` +
              `${String(Math.round(performance.now() - started))} ms of real time)`;
          }
          throw error;
        }
      }
      await act(async () => {
        await vi.advanceTimersByTimeAsync(0);
        await new Promise<void>((resolve) => {
          setImmediate(resolve);
        });
      });
    }
  };

  return {
    user: userEvent.setup({ advanceTimers: vi.advanceTimersByTimeAsync }),
    advance,
    until,
  };
}

/** Undoes {@link installFakeTime}; harmless when it was not called. */
export function restoreRealTime(): void {
  vi.useRealTimers();
  delete globals.jest;
}
