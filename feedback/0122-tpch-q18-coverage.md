---
id: "0122"
title: "TPC-H coverage 11/22 -> 12/22: Q18 dense order-quantity join with three carried attributes and top-100 fold"
status: done
priority: P1
area: [tpch, join, coverage, q18, carried, exactness]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Assess optimization headroom after 0121 and extend complete TPC-H coverage with Q18 by carrying three order attributes, summing quantity per order, filtering above 300 and folding exact top-100 rows"
compat: "Extends AIGEN_JOIN_MAX_CARRIED from 2 to 4, adds Q18 exports/plan/formatter/compare_q18, compares every carried column in bench exactness and adds a three-carried unit check; coverage becomes 12/22 bounded with general_sota=false and refreshed 26-scenario plus Parquet receipts."
---

# TPC-H coverage 11/22 -> 12/22: Q18 dense order-quantity join with three carried attributes and top-100 fold

## Summary

After 0121, the shared sparse policy remains unchanged: the Q8 sweep kept
block16 because block32 was within noise and dense/hash/native alternatives
lost.

This round extends complete Q18 coverage with a dense full-orders build, one
quantity SUM per order, three carried order attributes, a sum-above-300
filter and an exact top-100 totalprice fold.

### Exploration 1 (accepted): headroom check before structural coverage

- The 0120/0121 Q8 strategy sweep measured default 16-row block 4.96 ms,
  block32 4.91 ms (about 1% noise), dense fused 6.65 ms (+34%), forced hash
  24.36 ms (4.9x slower) and native target 5.37 ms (+8%); no shared sparse
  policy change cleared the predeclared 1% floor. The budget goes to structural
  coverage rather than tuning a threshold on one shape.
- Q18 needs three carried build attributes (`o_custkey`, `o_orderdate`,
  `o_totalprice_cents`), above the two-column ABI. `AIGEN_JOIN_MAX_CARRIED`
  rises from 2 to 4; `tests/test_join.c` exercises three carried columns and
  the bench exactness loop now compares every layout carried column instead
  of only indices 0 and 1.

### Exploration 2 (accepted): dense order build with three carried attributes

- `scripts/export_tpch.py` exports Q18 orders (orderkey, custkey, epoch-day
  orderdate, totalprice cents) and lineitem (orderkey, quantity cents), with
  raw Parquet mirrors for DuckDB standard three-table SQL.
- `src/aigen_join_bench.c` adds `q18_plan` (no predicates, one SUM, three
  carried columns), `q18_better` (totalprice descending, orderdate ascending,
  orderkey ascending tie-break) and `format_q18_answer` (qty above 30000 cents
  and an insertion-sorted top-100 array).
- `scripts/compare_q18.py` maps DuckDB DECIMAL atoms to integer tuples
  `(custkey, orderkey, orderdate, totalprice_cents, qty_cents)` and checks
  `c_name` from the customer mirror. SF1 returns 57 qualifying rows;
  SF2 has 117 qualifying rows and returns the exact top 100, whose boundary
  totalprice values are distinct so DuckDB's two-key order agrees with the
  tie-broken fold.

### Exploration 3 (negative/diagnostic): Q18 does not change shared policy

- Dense 0-predicate Q18 uses the admitted sorted-merge path with
  skip_mask/match_mask/wide_skip; no sparse override is promoted.
- The initial smoke expected 100 DuckDB rows at SF1 and failed eligibility on
  a 57-row count; the guard was corrected to require 1..100 rows and exact
  list equality. Both scales then matched row-for-row with zero mismatched
  groups.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0121 optimization headroom check                    |
| Q8 sweep and Q7 frame show no shared-policy gain                |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: TPC-H Q18 dense carried order-quantity join              |
| three carried attrs; SUM qty > 300; top-100 heap fold           |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact Q18 receipt check and bounded suite                |
| 26 scenarios; 12 complete queries; general_sota false           |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                                      | Change                                                        |
| --------------------------------------------------------------------------- | ------------------------------------------------------------- |
| `include/aigen_join.h`                                                      | carried-column admission 2 -> 4                               |
| `scripts/export_tpch.py`                                                    | Q18 encoded exports and raw Parquet mirrors                   |
| `src/aigen_join_bench.c`                                                    | Q18 plan/formatter, 8192-byte answers, all-carried validation |
| `scripts/compare_q18.py`                                                    | paired comparison against standard three-table Q18 SQL        |
| `tests/test_compare_q18.py`, `tests/test_auto_plan.py`, `tests/test_join.c` | parser/suite guards and three-carried reference check         |
| `Makefile`                                                                  | suite tool test and docs index entry                          |
| `docs/receipts/tpch-suite-q18-2026-12-21/`                                  | refreshed 26-scenario suite receipts including Q18 SF1/SF2    |
| `docs/receipts/parquet-q18-refresh-2026-12-21/`                             | refreshed Parquet read/write/grid receipts at the same digest |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools` and `test-suite-tools`; local `lint-docs`, `lint-public`,
  `code-lint` and `mr-lint`; changed-line coverage 63/70 executable changed
  lines (90.00%) in `src/aigen_join_bench.c` via gcov over Q18 SF1/SF2, the
  invalid-customer path and a synthetic tie/drop dataset.

## Decision log

| Observation                                                           | Decision                                                                      |
| --------------------------------------------------------------------- | ----------------------------------------------------------------------------- |
| Q8 sweep shows sparse block16 within noise of alternatives            | Keep shared policy; extend coverage with Q18                                  |
| Q18 needs three carried columns and top-100 above-300 fold            | Raise max carried to 4; compare all carried columns; filter/fold in formatter |
| SF1 has 57 qualifying rows; SF2 has 100 of 117 with distinct boundary | Compare exact 1..100 list and tie-broken order; no boundary ties observed     |
| Q18 runs 35.746/71.499 ms vs DuckDB 195.199/419.868 ms                | Promote Q18 as twelfth complete query; capacities 2M/4M                       |
| Suite has 26 scenarios, zero unresolved, geomean 0.123661 (8.09x)     | Refresh all receipts at frozen digest; keep general_sota=false                |

## Results

Paired quiet-eligible receipts at digest
`7028484a4c2467d6666c6814b125b4cdfbe48fd4c84f9d38a5d089173f236be7`:

| Scenario | ai-gen Q18 | DuckDB     | ratio    | speedup | rows | groups  | joined rows | object bytes |
| -------- | ---------: | ---------: | -------: | ------: | ---: | ------: | ----------: | -----------: |
| SF1      | 35.746 ms  | 195.199 ms | 0.183128 | 5.46x   | 57   | 1500000 | 6001215     | 1576         |
| SF2      | 71.499 ms  | 419.868 ms | 0.170290 | 5.87x   | 100  | 3000000 | 11997996    | 1576         |

The refreshed 26-scenario suite (`docs/receipts/tpch-suite-q18-2026-12-21/`)
has zero unresolved items, matching tree digest, twelve complete queries
`[q1, q3, q4, q6, q7, q8, q10, q12, q14, q15, q18, q19]`, geomean

ratio 0.123661 (8.09x), 26 wins and worst case 0.274272.

Refreshed Parquet receipts at the same digest: read 28.279/57.167 ms (ratios
0.233707/0.254734), eager 127.263/257.557 ms, write compare 131.709/263.892
ms (ratios 0.292408/0.286310), write grid turbo 122.36/251.98 ms

vs scalar 139.83/286.56 ms at identical bytes inside the 5% budget.
`general_sota` stays false.

## Remaining Unknowns

- Q18 carried columns are derived input features verified against raw-table
  SQL; complete coverage stays bounded at 12 of 22 with `general_sota=false`.
- Q18 is single-thread; four-thread Q4/Q7/Q8/Q10/Q12/Q14/Q15/Q18/Q19 remain
  future coverage work.
