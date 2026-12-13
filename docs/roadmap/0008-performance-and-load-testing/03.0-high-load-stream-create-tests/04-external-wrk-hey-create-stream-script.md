# 04 - External `wrk`/`hey` create-stream script

**Parent task:** 03.0 High-load / stream-of-URL-creation tests
**State:** ⬜ Not started
**Depends on:** none
**Blocks:** none

## Objective

Provide a documented, **manual** socket-level load script that streams `link.create`
requests at a locally-running server with `wrk`/`hey`, for operators doing real
capacity runs against the project's own service. This complements the in-process
CI tests (which cannot exercise the kernel TCP stack). Script + docs handed to
`cpp-expert` (shell/tooling); not a CTest target. See
[00-decision-record.md](/docs/roadmap/0008-performance-and-load-testing/00-decision-record.md) §3.

## Files to add

```text
scripts/load/wrk_create_stream.sh        # manual wrk/hey create-stream driver
```

Plus a documentation reference in `docs/benchmarking.md` (finalised in Task 05.0).

## Requirements

1. The script starts (or assumes) a locally-running server and drives a stream of
   `POST /api/v1/links` creates at `http://127.0.0.1:<port>` using `wrk` (with a
   Lua body-generator for unique synthetic targets) and/or `hey`, following the
   exact tooling style already in `docs/benchmarking.md`.
2. It **targets `127.0.0.1` only** and refuses (or loudly warns) if pointed at a
   non-loopback host - this is capacity engineering of the project's own service,
   not load against a third party (SC9).
3. It reports, in the `docs/benchmarking.md` baseline-table shape (RPS, p50, p95,
   p99, error %, CPU %, RSS MB) for a "create link" row, and follows the
   methodology (warm-up, ≥3 runs, median + variance, identical dataset/config).
4. It is **not** a CTest target and carries no CTest label - it is operator
   tooling, run by hand, documented as such.
5. It must not require or log any secret: no analytics salt, no token; synthetic
   target URLs only (SC7).
6. Document prerequisites (`wrk`/`hey` installed), how to start the server in a
   comparable Release configuration, and how to record the run into the baseline
   table / note it alongside the in-process history (the two are complementary:
   in-process is the CI trend, socket-level is the manual capacity snapshot).

## Constraints

- POSIX shell, consistent with existing `scripts/`; no new heavy dependency
  beyond `wrk`/`hey`.
- Loopback only; never a third-party host (SC9).
- Not a CTest target; purely manual operator tooling.
- `cpp-expert` (shell/tooling) implements; `app-architect` specifies;
  `testing-expert` reviews that the methodology matches `docs/benchmarking.md`.

## Success criteria

- [ ] `scripts/load/wrk_create_stream.sh` streams creates at `127.0.0.1` and
      reports the `docs/benchmarking.md` baseline-table row for "create link".
- [ ] It refuses / loudly warns on a non-loopback target.
- [ ] It is documented in `docs/benchmarking.md` and is not a CTest target.
- [ ] It logs no secret and uses synthetic targets only.
- [ ] Prerequisites, Release-server startup, and result-recording steps are
      documented.
