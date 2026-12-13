# 02 - Update benchmarking methodology

**Parent task:** 05.0 Tests, docs, and rollout
**State:** ⬜ Not started
**Depends on:** 04.0 (store + tool exist)
**Blocks:** 03 (acceptance pass)

## Objective

Grow `docs/benchmarking.md` a **"Historical trace"** section so its single-
snapshot baseline tables are tied to the append-only history the milestone adds,
and reference the new in-process benchmarks and the `wrk`/`hey` create-stream
script. Doc edit handed to `docs-updater`/`cpp-expert`.

## Files to modify

```text
docs/benchmarking.md
```

## Requirements

1. Add a **"Historical trace"** section explaining that, beyond the one-shot
   baseline report table, every perf/load benchmark now appends a record to the
   results-history store (SC4 fields), and that `tools/perf_trend_report.py`
   renders the trend across runs. State plainly that the store is test/ops
   tooling, outside the command model and the `db.*` allowlist (SC1).
2. Keep the existing "Baseline report format", "Required comparisons", and
   "Methodology" sections; extend "Required comparisons" to point at the real
   benchmarks that now produce them (analytics enabled-vs-disabled is Task
   02.0/04; create link is Task 02.0/01 and the `wrk`/`hey` script; steady-state
   + saturation is Task 03.0).
3. Add a short subsection for the **`wrk`/`hey` create-stream script**
   (`scripts/load/wrk_create_stream.sh`): loopback-only, manual, not a CTest
   target, reports into the baseline table shape - complementing the in-process
   CI history (SC9).
4. Reiterate the methodology contract (warm-up, ≥3 runs, median + variance,
   identical dataset/config) and note that a record whose run is `UNRELIABLE`
   (high spread) is excluded from gate checks (SC5).
5. State the Release-only rule (SC2) and that Debug numbers are never recorded or
   compared.

## Constraints

- Keep the document's existing section structure; add, don't rewrite.
- Loopback-only framing for any external tooling (SC9).
- No secrets/PII in examples; synthetic targets only (SC7).
- `docs-updater`/`cpp-expert` edit; `app-architect` specifies; `testing-expert`
  confirms the methodology matches the built harness.

## Success criteria

- [ ] A "Historical trace" section exists, ties the baseline tables to the
      append-only history, and names the trend tool.
- [ ] The store's outside-the-command-model / not-`db.*` boundary is stated.
- [ ] "Required comparisons" points at the real benchmarks that now produce
      them; a `wrk`/`hey` create-stream subsection (loopback, manual, not CTest)
      is added.
- [ ] The warm-up/≥3-runs/median+variance/identical-dataset methodology and the
      Release-only rule are restated.
- [ ] No secret/PII in examples.
