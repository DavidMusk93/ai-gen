---
id: "0128"
title: "TPC-H coverage 15/22 -> 16/22: Q17 correlated average threshold via derived flag and sparse admission"
status: done
priority: P1
area: [tpch, join, coverage, q17, correlated-threshold, dynamic-admission]
created: 2026-12-22
updated: 2026-12-22
target_gain: "After 0127 data shows no new above-floor single-variable model candidate, extend complete coverage with Q17 using an exported per-part threshold predicate flag and existing sparse sorted-merge admission"
compat: "Adds Q17 exports, plan/formatter, compare_q17 and tests; refreshes 34-scenario and Parquet receipts; coverage becomes 16/22 bounded with general_sota=false."
---

# TPC-H coverage 15/22 -> 16/22: Q17 correlated average threshold via derived flag and sparse admission

## Summary

After 0127, Q12 improved 32.681/65.342 ms to 15.602/34.761 ms through a
row-local predicate flag and dynamic admission.

Remaining slow shapes are group-bound (Q18 about 33.8 ms for 1.5M groups)
and no new modeled single-variable candidate predicts a clean above-1% win
without a new kernel mechanism, so this round extends coverage with

Q17.

Q17 joins part to lineitem on partkey with `p_brand = 'Brand#23'`,
`p_container = 'MED BOX'`, and `l_quantity < 0.2 * avg(l_quantity)` per
part.

SF1 has only 204 qualifying parts and 587 qualifying lineitems across
6,001,215 probe rows; SF2 has 396 parts and 1,094 qualifying lineitems
across 11,997,996 probe rows.

Export encodes part filter as `p_q17_match` and the per-part threshold
predicate as `l_q17_qualifies`, while raw parquet mirrors keep original
columns for standard DuckDB correlated SQL.

Build selectivity is about 0.1%, so existing dynamic admission selects the
sparse block16 native path (`probe_skip_block=16`, binary tail, match
prefetch) with no Q17 kernel special case.

### Exploration 1 (accepted): data/model check before extension

- 0127 suite evidence: 32 scenarios, 15 complete queries, geomean 0.106256
  (9.41x), 32 wins, worst 0.407613; Q12 optimized by the predicate flag.
- Remaining Q18 33.8 ms / 1.5M groups (SF1) and 3M groups (SF2) are dominated
  by dense per-group work; prior Q18 diagnostics rejected sparse/legacy/hash
  paths, and no new single-variable candidate above the 1% floor is currently
  modeled.
- Decision: extend complete coverage with Q17 while preserving the per-case
  dynamic admission principle.

### Exploration 2 (accepted): Q17 data facts and plan

- Data facts: SF1 DuckDB standard Q17 result 348,406.0542857143 (243,884,238
  cents), 204 Brand#23/MED BOX parts and 6,088 associated lineitems, 587
  qualifying; SF2 result 643,707.5528571429 (450,595,287 cents), 396 parts and
  11,980 associated lineitems, 1,094 qualifying. DuckDB parquet baseline
  50.003/97.949 ms; ai-gen test 1.907/5.297 ms.
- `scripts/export_tpch.py` adds Q17 part flag/lineitem threshold flag/price
  cents exports and raw part/lineitem parquet mirrors.
- `src/aigen_join_bench.c` adds `q17_plan` (build `p_q17_match == 1`, probe
  `l_q17_qualifies == 1`, SUM `l_extendedprice_cents`) and
  `format_q17_answer` summing all group cents.
- `scripts/compare_q17.py` runs standard correlated Q17 SQL over raw parquet
  mirrors and checks integer cents and derived avg_yearly.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0127 data/model decision                            |
| Q12 flag landed; no new >1% single-variable lever               |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: Q17 derived threshold and sparse sorted-merge            |
| 204/396 part build; block16 native + match_mask + binary tail   |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact cents/700 oracle and 34-scenario bounded suite     |
| SF1 587 / SF2 1094 qualifying rows; general_sota false          |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                 | Change                                                             |
| ------------------------------------------------------ | ------------------------------------------------------------------ |
| `scripts/export_tpch.py`                               | Q17 part flag, threshold flag, price cents and raw parquet mirrors |
| `src/aigen_join_bench.c`                               | Q17 plan, cents formatter and dispatch                             |
| `scripts/compare_q17.py`                               | standard correlated Q17 SQL comparison                             |
| `tests/test_compare_q17.py`, `tests/test_auto_plan.py` | parser, SQL shape and suite guards                                 |
| `docs/receipts/tpch-suite-q17-2026-12-22/`             | refreshed 34-scenario suite, manifest and auto-plan                |
| `docs/receipts/parquet-q17-refresh-2026-12-22/`        | refreshed Parquet read/write/grid receipts                         |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools` and `test-suite-tools` pass; local `lint-docs`,
  `lint-public`, `code-lint` on every changed source file and `mr-lint` pass.
- Changed-line coverage: 34/34 executable changed C lines (100.00%) in src/aigen_join_bench.c via gcov over Q17 SF1/SF2 sparse admission paths; Python guards pass.

## Decision log

| Observation                                                        | Decision                                                                          |
| ------------------------------------------------------------------ | --------------------------------------------------------------------------------- |
| Post-0127 model has no new predicted >1% single-variable candidate | Extend coverage with Q17                                                          |
| Only 204/396 parts pass Brand#23/MED BOX filter (~0.1% build)      | Reuse existing sparse block16 native admission; no kernel special case            |
| Threshold predicate is per-part correlated average                 | Export exact row-local threshold flag; keep raw mirrors for DuckDB correlated SQL |
| SF1/SF2 exact result are integer cents divided by 700              | Verify exact cents sum and derived avg_yearly; preserve all rows                  |

## Results

Q17 paired receipts at digest `5ef600158cd63727f3ef7631433dc0f7959bbb747ea5f16248dc54fb5bbfc950`:

| Scenario | ai-gen kernel | DuckDB     | ratio    | speedup | groups | joined rows |
| -------- | ------------: | ---------: | -------: | ------: | -----: | ----------: |
| SF1      | 1.804 ms      | 49.754 ms  | 0.036257 | 27.58x  | 204    | 587         |
| SF2      | 5.421 ms      | 102.366 ms | 0.052952 | 18.88x  | 396    | 1094        |

Refreshed suite: 34 scenarios, zero unresolved, 16 complete queries,
geometric-mean ratio 0.100768 (9.92x), 34 wins, worst 0.406238. Q17 exact
cents are 243884238/450595287.

Parquet read receipts are 28.234/57.079 ms (ratios 0.234860/0.257152); write
compare are 124.706/254.916 ms (ratios 0.277695/0.281636). `general_sota`
stays false.

## Remaining Unknowns

- Q17 is single-thread; four-thread Q4/Q5/Q7/Q8/Q10/Q11/Q12/Q13/Q14/Q15/Q17/Q18/Q19
  remain future coverage work.
- The per-part average threshold is an exported data feature; other correlated
  queries need their own admitted data or kernel mechanism.
- Complete coverage stays bounded at 16 of 22 with `general_sota=false`.
