---
id: "0163"
title: "Wave 2: cost-gated string boolean short-circuit and terminal candidate closure audit"
status: done
priority: P0
area: [fullchain, filter, predicate, routing, closure, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Short-circuit boolean AND/OR only when both operands carry string work and the OR is not a leaf string-IN list, cutting q19 filter latency while keeping numeric-heavy predicates branchless; document closure of all framework candidate rules."
compat: "Adds plan_expr_has_string/short-circuit predicate classification, filter profile field string_short_circuit, framework regime filter_string_short_circuit_routed, excludes string-kernel and short-circuit rows from stale candidates; exact oracle and fair receipts unchanged."
---

# Wave 2: cost-gated string short-circuit and closure audit

## Summary

- `aigen_rel_codegen` now short-circuits boolean `AND`/`OR` only when both
  operands contain string work (string columns/constants/LIKE/affix/etc) and
  the node is not an `OR` of two leaf string comparisons (string-IN lists).
- Numeric/date boolean chains remain branchless bitwise logic; this avoids
  the branch-misprediction regression measured on q12 when unconditional
  short-circuiting was first tried.
- q19 lineitem and part filters short-circuit, cutting q19 filter profile from
  141.4 ms to about 116.7 ms and q19 SF2 end-to-end from 534 to about 506 ms;
  q12/q21/q16/q4 stay neutral within noise.
- Profile adds `string_short_circuit`; framework facts add
  `string_short_circuit_nodes/rows/present`, regime
  `filter_string_short_circuit_routed`; stale candidate rules now exclude
  queries already handled by string kernels or short-circuit routing.
- `docs/terminal-state.md` records terminal performance criteria and the
  disposition matrix for every remaining candidate rule.

## A/B evidence

Paired A/B previous main vs Wave 2 (exact oracle, identical output hash):

| Query   | Old ms | New ms | New / old |
| ------- | -----: | -----: | --------: |
| q3 SF2  | 737.54 | 733.31 | 0.9943    |
| q4 SF2  | 574.91 | 575.11 | 1.0004    |
| q12 SF2 | 701.59 | 702.02 | 1.0006    |
| q16 SF1 | 69.47  | 69.66  | 1.0027    |
| q19 SF2 | 534.11 | 506.08 | 0.9475    |
| q21 SF2 | 994.48 | 994.92 | 1.0004    |
| q22 SF2 | 92.75  | 93.58  | 1.0090    |

Unconditional short-circuit was rejected after measuring q12 +8.4% due to
branch mispredictions on cheap date comparisons; restricting to string-bearing
operands and leaf-OR exclusion removed that regression.

## Fresh closure receipts

- 44 fair receipts refreshed: all exact, eligible, quiet-verified in
  `0.140391-0.497811` of DuckDB time; worst is q16 SF1 at
  `0.497811`, still at or below the terminal
  `0.50` line.
- q16 SF2 `0.442050`; q19 SF1/SF2
  `0.160336` / `0.155645`.
- SF2 profile suite 22 cases, 0 failures; global regimes include
  `filter_string_short_circuit_routed`; q13 source-tiled candidate closed by
  string-kernel recognition and q19 string filter candidate closed by
  short-circuit regime.

## Candidate closure

See [`docs/terminal-state.md`](../docs/terminal-state.md) for the full
disposition matrix. In summary:

- Implemented and recorded as regimes: raw predicate pushdown, dense-domain
  direct join, host-only join compile skip, string like kernel, string
  boolean short-circuit.
- Measured and rejected: probe-heavy direct join, single-column raw date
  admission, unconditional boolean short-circuit.
- Closed by rule refinement: q13 source tiled fusion (already string kernel),
  q19 string filter candidate (short-circuit regime), q22 residual small
  filter (branch cost rejection).
- Residual accepted/deferred with explicit bounds: codegen compile budget
  residual, multi-consumer fan-out outside current chains, group compact state
  layout.

## Verification gates

- Local `make test`, `make test-filc`, framework 15 tests; remote
  `test_rel_kernel`, `test_rel`, profile runner pass.
- `code-lint` changed files 0 findings; `md-lint` all docs/feedback/README;
  `check-public-tree.py`; `git diff --check`.
- Final 44 receipts and profile bound to new repo digest; all fair receipts
  exact/eligible/quiet.

## Files

| Component                                                                      | Role                                                      |
| ------------------------------------------------------------------------------ | --------------------------------------------------------- |
| `src/aigen_rel_codegen.c`                                                      | Cost-gated boolean short-circuit and predicate classifier |
| `include/aigen_rel_exec.h`                                                     | Filter short-circuit declaration                          |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`, `src/aigen_rel_lane.c` | Profile field fill/serialization                          |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py`                      | Short-circuit facts/regime, candidate exclusions, tests   |
| `docs/terminal-state.md`                                                       | Terminal criteria and candidate closure matrix            |
| `docs/fullchain-optimization-framework.md`                                     | Policy/regime updates                                     |
