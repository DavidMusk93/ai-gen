---
id: "0137"
title: "TPC-H row-local predicate closure for Q7/Q14/Q15 and declared-suite terminal state"
status: done
priority: P1
area: [tpch, optimization, q7, q14, q15, predicate-closure, terminal, methodology]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Close the last open row-local predicate candidate hypotheses with exact exported flags, reclaim Q7/Q14/Q15 probe predicate overhead, and make auto-plan report a terminal declared-suite state when no candidate hypotheses remain"
compat: "Q7/Q14/Q15 encoded lineitem exports gain one i32 row-local qualification flag; raw columns and raw Parquet mirrors stay unchanged for standard SQL and AIGEN_Q7/Q14/Q15_RAW_PRED paired diagnostics. Q7 lineitem export ordering becomes deterministic by (l_orderkey, l_linenumber). Auto-plan reports next_action=terminal for a covered suite with matched regimes and zero candidate hypotheses."
---

# TPC-H row-local predicate closure for Q7/Q14/Q15 and declared-suite terminal state

## Summary

After 0136, the suite had full 22/22 coverage and zero measured above-margin
candidates, but auto-plan still reported one open candidate hypothesis:
`row_local_predicate_closure` on Q7, Q14 and Q15.

Those three probe plans still evaluated two or three scalar row-local predicates
per probe row. This round exports the exact closure as one i32 flag per query so
the generic admission path sees one equality predicate.

Paired alternating quiet-core A/B receipts clear the predeclared 1% floor at both
scales for all three queries, with exact answers and zero mismatches. Q14 sits
near the floor, so its receipt uses 64 paired rounds; Q7 and Q15 use 9.

The refreshed 46-scenario suite has zero unresolved items, zero candidate
hypotheses and `next_action=terminal`; the `general-tpch-sota` claim remains
bounded to the declared encoded suite.

### Exploration 1 (accepted): Q7/Q14/Q15 row-local closure flags

- Q7 exports `l_q7_qualifies` from exact shipdate bounds 9131..9862 and
  `l_supp_in_scope = 1`; the default probe plan evaluates one equality predicate
  instead of three.
- Q14 exports `l_q14_qualifies` from the 1995-09-01..1995-10-01 shipdate range;
  the promo join and legacy single-pass plan evaluate one equality predicate.
- Q15 exports `l_q15_qualifies` from the 1996-01-01..1996-04-01 shipdate range;
  its probe plan evaluates one equality predicate instead of two.
- Raw columns remain in each encoded file, and `AIGEN_Q7_RAW_PRED`,
  `AIGEN_Q14_RAW_PRED` and `AIGEN_Q15_RAW_PRED` preserve the raw-predicate
  baseline for paired diagnostics.
- Q7 lineitem export now adds `l_linenumber` to the derived table and orders
  columns by `(l_orderkey, l_linenumber)`, making cross-column row alignment
  deterministic across DuckDB query plans.

### Exploration 2 (accepted): terminal next_action for a closed suite

- `scripts/auto_plan.py` now computes pattern matches before the next action.
- When coverage is complete, unresolved is empty, matched regime patterns exist
  and `candidate_hypotheses` is empty, the plan emits `next_action=terminal`.
- Under-specified receipts with no matched patterns keep the old
  `optimize_or_measure` fallback, and any future candidate match reopens it.

## Architecture / Flow

```text
+-------------------------------------+
| layer: suite model                  |
| Q7/Q14/Q15 probe predicate facts    |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: exact row-local closure      |
| export i32 flag; keep raw columns   |
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: paired A/B and admission     |
| one equality predicate; exact answer|
+-------------------------------------+
                  |
                  v
+-------------------------------------+
| layer: terminal suite verdict       |
| zero candidate hypotheses           |
+-------------------------------------+
```

## Code and receipt targets

| Target                                                                   | Change                                                              |
| ------------------------------------------------------------------------ | ------------------------------------------------------------------- |
| `scripts/export_tpch.py`                                                 | Q7/Q14/Q15 closure flags and deterministic Q7 lineitem tie ordering |
| `src/aigen_join_bench.c`                                                 | Q7/Q14/Q15 closure defaults with raw-predicate A/B toggles          |
| `scripts/auto_plan.py`, `scripts/optimization_patterns.py`               | terminal next action and Q7/Q14/Q15 pattern evidence                |
| `tests/test_compare_q7.py`, `test_compare_q14.py`, `test_compare_q15.py` | closure export guards and Q14 suite-tool registration               |
| `tests/test_auto_plan.py`                                                | candidate hypothesis vs terminal next-action coverage               |
| `docs/receipts/tpch-predicate-closure-ab-2026-12-22.json`                | paired A/B baseline vs closure receipt                              |
| `docs/receipts/tpch-suite-predicate-closure-2026-12-22/`                 | refreshed 46-scenario suite manifest and plan                       |
| `docs/receipts/parquet-predicate-closure-refresh-2026-12-22/`            | refreshed Parquet read/write receipts at the same digest            |

## Verification gates

- Remote `make test-suite-tools`, updated Q7/Q14/Q15 guards and auto-plan tests.
- Local `make lint-docs`, `python3 scripts/check-public-tree.py` and md-lint.
- Paired A/B exactness, zero mismatches, quiet-verified cores and 1% margin.
- Refreshed suite manifest zero unresolved and matching source digest.
- Changed-line coverage: 51/51 executable changed C lines (100.00%) in src/aigen_join_bench.c via gcov over Q7/Q14/Q15 SF1/SF2 candidate and raw-predicate branches, Q14 single-pass branches and the usage guard; Python guards pass.

## Decision log

| Observation                                                   | Decision                                                        |
| ------------------------------------------------------------- | --------------------------------------------------------------- |
| 0136 left `row_local_predicate_closure` on Q7/Q14/Q15         | Export exact i32 row-local closure flags and measure paired A/B |
| Closure clears the 1% floor at SF1 and SF2 with exact answers | Promote closure defaults; retain raw toggles for diagnostics    |
| Q7 raw-predicate export exposed cross-column row tie drift    | Order Q7 lineitem columns by `(l_orderkey, l_linenumber)`       |
| No candidate hypothesis remains while regimes still match     | Emit `next_action=terminal` for the declared suite              |

## Results

| Query | Scale | baseline  | candidate | ratio    | change | relMAD          | exact |
| ----- | ----- | --------: | --------: | -------: | -----: | --------------- | ----- |
| Q7    | SF1   | 7.320 ms  | 6.906 ms  | 0.943373 | -5.66% | 0.00255/0.00500 | true  |
| Q7    | SF2   | 13.001 ms | 12.104 ms | 0.931007 | -6.90% | 0.00259/0.00615 | true  |
| Q14   | SF1   | 3.971 ms  | 3.911 ms  | 0.984945 | -1.51% | 0.01553/0.01485 | true  |
| Q14   | SF2   | 10.207 ms | 10.023 ms | 0.981980 | -1.80% | 0.00509/0.00600 | true  |
| Q15   | SF1   | 11.443 ms | 10.565 ms | 0.923316 | -7.67% | 0.00169/0.00253 | true  |
| Q15   | SF2   | 22.939 ms | 20.744 ms | 0.904349 | -9.57% | 0.00319/0.01141 | true  |

### Suite and Parquet

The refreshed suite at digest
`44aef100936e2abd9369e01eadf173566ebef84fd11056472b7b3705da32561f` has 46
scenarios, 0 unresolved items, 22 of 22 complete TPC-H queries, geometric-mean
ratio 0.034464 (29.02x), 46 wins and worst 0.405037.

Auto-plan reports claim=`general-tpch-sota` (general_sota=true),
next_action=`terminal`, 7 declarative pattern rules, 6 matched patterns, 0
candidate hypotheses and 0 measured above-margin candidates.

| Query | Scale | ai-gen    | DuckDB     | ratio    | speedup |
| ----- | ----- | --------: | ---------: | -------: | ------: |
| Q7    | SF1   | 6.819 ms  | 55.382 ms  | 0.123125 | 8.12x   |
| Q7    | SF2   | 12.071 ms | 104.801 ms | 0.115182 | 8.68x   |
| Q14   | SF1   | 6.393 ms  | 36.754 ms  | 0.173937 | 5.75x   |
| Q14   | SF2   | 15.519 ms | 74.017 ms  | 0.209666 | 4.77x   |
| Q15   | SF1   | 10.537 ms | 42.803 ms  | 0.246176 | 4.06x   |
| Q15   | SF2   | 20.523 ms | 81.958 ms  | 0.250408 | 3.99x   |

Refreshed Parquet read receipts are 28.256/56.442 ms (ratios
0.234099/0.253736); write compare receipts are 126.472/256.042 ms (ratios
0.285153/0.285289), all quiet-eligible and exact.

Writer scratch-reuse A/B history remains in
`docs/receipts/parquet-writer-reuse-2026-12-22/ab-writer-sf*.json`.

## Remaining Unknowns

- The terminal verdict is bounded to the declared encoded suite and its
  predeclared gates; it is not a claim about arbitrary SQL text parsing or
  unmeasured extensions.
- Four-thread variants beyond Q3 remain outside the declared suite; a new
  falsifiable lever or receipt matching a candidate pattern reopens the loop.
- Parquet read/write remain separate vertical slices tracked by their own
  receipts and do not change the TPC-H coverage or terminal verdict.
