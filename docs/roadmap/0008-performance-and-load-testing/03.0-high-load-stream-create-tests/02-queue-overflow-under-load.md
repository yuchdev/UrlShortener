# 02 - Queue-overflow behaviour under load

**Parent task:** 03.0 High-load / stream-of-URL-creation tests
**State:** ⬜ Not started
**Depends on:** 01 (load driver)
**Blocks:** none

## Objective

Under sustained concurrent load, observe `BoundedClickEventQueue`'s
drop-on-overflow behaviour and prove the best-effort analytics contract holds:
when the queue saturates, enqueue drops are silent and must not degrade the
request path's latency or change its outcome. New benchmark handed to
`cpp-expert`.

## Files to add

```text
tests/load/analytics/queue_overflow_under_load.cpp
```

This is the **load** counterpart to Task 02.0 subtask 04's `perf`-label
`queue_overflow_redirect_tail_latency`: that one measures tail latency at the
overflow point; this one holds the system in sustained overflow under the
multi-threaded `LoadDriver` and characterises drop rate vs offered load.

## Requirements

1. Use the Task 03.0/01 `LoadDriver` to drive the request path (redirect and/or
   create, whichever feeds the analytics hook) hard enough to keep
   `BoundedClickEventQueue` at its bound, optionally slowing or starving the
   `AnalyticsWorker`/repository so the queue stays full.
2. Report, per offered-load level: the **drop rate** (dropped / offered events),
   the request path's latency distribution **while overflow is occurring**, and
   the request **error rate** (which must stay unaffected by analytics overflow).
3. Assert the contract advisorily: request latency and error rate under overflow
   are within the degradation envelope of the no-overflow baseline from subtask
   01 - analytics overflow must not materially harm the request path. A breach is
   reported (advisory), not a hard failure unless explicitly gated (SC8).
4. Records: drop_rate (fraction), queue_drops (count), request p50/p95/p99, and
   error_rate, through the `PerfRecorder`, with units.
5. SC5 methodology; `skip_if_not_release()`; `UNRELIABLE` suppression.
6. Best-effort, silent overflow is the correct behaviour - the benchmark proves
   drops happen silently and harmlessly, it does not treat a drop as an error.

## Constraints

- In-process; new `load` label; `RUN_SERIAL`; larger `TIMEOUT`.
- Release-only; advisory (SC8).
- No analytics salt, no raw client id in output/records (SC7); synthetic events.
- `cpp-expert` implements; `testing-expert` reviews that genuine overflow is
  reached and the contract is exercised; `app-architect` specifies.

## Success criteria

- [ ] `load__queue_overflow_under_load` drives sustained overflow and reports
      drop rate, request latency under overflow, and request error rate.
- [ ] It advisorily confirms request latency/error rate under overflow stay
      within the subtask-01 baseline envelope.
- [ ] Records drop_rate/queue_drops/latency/error_rate through the recorder with
      units; Debug skips; unreliable runs marked.
- [ ] A drop is treated as expected best-effort behaviour, never as an error.
