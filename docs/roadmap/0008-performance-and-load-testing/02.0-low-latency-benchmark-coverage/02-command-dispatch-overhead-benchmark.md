# 02 - Command-dispatch overhead benchmark

**Parent task:** 02.0 Low-latency benchmark coverage
**State:** ⬜ Not started
**Depends on:** 01.0/04 (PerfRecorder)
**Blocks:** none

## Objective

Measure the cost of the command-dispatch envelope itself - validate → authorize
(`AccessGuard`) → `ArgSpec` check → handler lookup - **independently of HTTP**,
by calling `CommandRegistry::execute` directly. This isolates the per-command
overhead the unified command model adds, separate from any transport. New
benchmark handed to `cpp-expert`.

## Files to add

```text
tests/perf/dispatch/command_dispatch_overhead.cpp
```

## Requirements

1. Construct a full `CommandRegistry` (the documented command set, as the
   redirect guard's `RegistryPresence` does) and call `execute` directly with
   prepared `CommandRequest`s - no router, no HTTP, no socket.
2. Scenarios that isolate envelope cost:
   - a trivial read-only command (e.g. `command.list` or `link.get`) so most of
     the measured time is envelope, not handler work;
   - an **authorization-denied** path (a command requiring a control the caller
     lacks) so the `AccessGuard` rejection cost is tracked;
   - an **ArgSpec-rejection** path (missing/invalid arg) so the validation
     rejection cost is tracked.
3. The point is relative overhead, not absolute handler cost: report each
   scenario's latency and, where useful, a ratio against the trivial read, so a
   future change that bloats the envelope is visible.
4. Follow SC5 (warm-up, ≥3 runs, median+variance, identical dataset) and reuse
   the calibration normalisation. Record through the `PerfRecorder`; use
   `skip_if_not_release()`.
5. Advisory only; `UNRELIABLE` suppression on high self-spread.
6. Must not include any redirect-fast-path header (this benchmark is the command
   plane; keep the redirect isolation boundary intact per `CLAUDE.md`).

## Constraints

- Direct `CommandRegistry::execute` calls; no transport, no socket; standalone
  `main()`.
- Release-only; `perf` label; `RUN_SERIAL`; `TIMEOUT 300`.
- Local-operator role for the happy path; construct an explicitly lower-privilege
  control set for the authorization-denied scenario.
- No secrets/PII (SC7).
- `cpp-expert` implements; `testing-expert` reviews; `app-architect` specifies.

## Success criteria

- [ ] `dispatch__command_dispatch_overhead` measures a trivial command, an
      authorization-denied path, and an ArgSpec-rejection path via direct
      `CommandRegistry::execute`.
- [ ] It reports per-scenario latency (and overhead ratios) and records them
      through the `PerfRecorder`.
- [ ] Debug skips; advisory on regression; unreliable runs are marked.
- [ ] No redirect-fast-path header is included.
