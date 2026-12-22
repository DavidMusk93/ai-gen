---
id: "0120"
title: "TPC-H coverage 9/22 -> 10/22: Q8 market-share join with dimension flags and carried year"
status: done
priority: P1
area: [tpch, join, coverage, q8, export, exactness]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Assess remaining optimization space after 0119 and extend complete TPC-H coverage with Q8 by encoding dimension predicates as exact flags and summing total and Brazil revenue atoms in one carried-year pass"
compat: "Adds Q8 export flags, benchmark plan and year formatter, compare_q8 tool, auto_plan/suite acceptance and tests; existing 20 scenarios remain exact. Complete coverage becomes 10/22 with general_sota=false; receipts refreshed at the new digest."
---

# TPC-H coverage 9/22 -> 10/22: Q8 market-share join with dimension flags and carried year

## Summary

After 0119, local single-thread policy is admission-driven and structural
rewrites are low-return.

This round extends complete coverage with Q8: orders in 1995-1996 from
America-region customers join part-type-filtered lineitems, carrying order
year and summing total and Brazil revenue atoms in one pass.

### Exploration 1 (accepted): exact dimension flags and one carried-year pass

- `scripts/export_tpch.py` exports Q8 orders with orderdate, year and an exact
  America-region customer flag, and Q8 lineitem with part-type flag, Brazil
  supplier indicator and price/discount atoms; raw part/supplier/customer/
  nation/region/lineitem Parquet mirrors feed DuckDB's standard eight-table SQL.
- The first Q8 binary smoke double-scaled price/discount in the export outer
  expressions (values already converted in the subquery), producing huge
  atoms; fixing the expressions restored exact matches on both scales.
- `src/aigen_join_bench.c` adds the Q8 plan: build orderdate 9131..9862 and
  America flag, probe part-type flag, SUM total and Brazil revenue atoms,
  carried `o_year`, and a year-fold formatter.
- `scripts/compare_q8.py` validates year/total/Brazil atoms against DuckDB
  standard Q8 SQL; auto_plan/tests/Makefile accept and gate `compare_q8`.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0119 optimization headroom check                    |
| shared strategy tuned; structural work low-return               |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: Q8 dimension flags and carried-year join                 |
| America orders; part-type flag; Brazil indicator; two SUMs      |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact eight-table receipt check and bounded suite        |
| 22 scenarios; 10 complete queries; general_sota false           |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                            | Change                                                        |
| ------------------------------------------------- | ------------------------------------------------------------- |
| `scripts/export_tpch.py`                          | Q8 orders/lineitem flags and raw dimension Parquet mirrors    |
| `src/aigen_join_bench.c`                          | Q8 plan, validation and carried-year revenue formatter        |
| `scripts/compare_q8.py`                           | Paired comparison against standard eight-table Q8 SQL         |
| `scripts/auto_plan.py`, `tests/test_auto_plan.py` | Accept and validate `compare_q8` suite scenarios              |
| `tests/test_compare_q8.py`                        | Answer parser and standard-query guards                       |
| `docs/receipts/tpch-suite-q8-2026-12-21/`         | Refreshed 22-scenario suite receipts including Q8 SF1/SF2     |
| `docs/receipts/parquet-q8-refresh-2026-12-21/`    | Refreshed Parquet read/write/grid receipts at the same digest |

## Verification gates

- Local/remote gates, md-lint, code-lint, mr-lint and changed-line coverage.

## Decision log

| Observation                                                              | Decision                                                           |
| ------------------------------------------------------------------------ | ------------------------------------------------------------------ |
| Q8 needs part/supplier/customer/nation/region predicates across 8 tables | Encode exact dimension flags at export; keep raw Parquet for SQL   |
| First smoke double-scaled price/discount causing huge atoms              | Remove duplicate scaling; re-export and verify exact matches       |
| Q8 runs 6.194/12.592 ms vs DuckDB 46.730/89.835 ms                       | Promote Q8 as tenth complete query; bounded 10/22 claim            |
| Suite has 22 scenarios, zero unresolved, geomean 0.118042 (8.47x)        | Refresh all receipts at the frozen digest; keep general_sota=false |

## Results

Paired quiet-eligible receipts at digest
`1f19dfd53058dc1d5633ccec9acb1759a131ea17660e1b1521b16254407b4d4b`:

| Scenario | ai-gen Q8 | DuckDB    | ratio    | answer atoms (1995 / 1996)                                                      | groups | joined rows | object bytes |
| -------- | --------: | --------: | -------: | ------------------------------------------------------------------------------: | -----: | ----------: | -----------: |
| SF1      | 6.194 ms  | 46.730 ms | 0.132550 | total 474,975,177,405 / 465,072,986,223; Brazil 16,356,193,155 / 19,293,795,273 | 91179  | 2603        | 4512         |
| SF2      | 12.592 ms | 89.835 ms | 0.140165 | total 931,634,434,561 / 912,089,088,033; Brazil 37,821,345,829 / 37,694,346,315 | 181281 | 5091        | 4512         |

The refreshed 22-scenario suite (`docs/receipts/tpch-suite-q8-2026-12-21/`)
has zero unresolved items, matching tree digest, ten complete queries
`[q1, q3, q4, q6, q8, q10, q12, q14, q15, q19]`, geomean ratio 0.118042

(8.47x), 22 wins and worst case 0.280835 (Q12 SF2).

Refreshed Parquet receipts at the same digest: read 28.497/57.755 ms (ratios
0.230978/0.253312), eager 128.522/261.469 ms, write compare 123.842/252.433
ms (ratios 0.279373/0.280771), write grid turbo 133.69/252.95 ms

vs scalar 148.83/285.64 ms at identical bytes inside the 5% budget.
`general_sota` stays false.

## Remaining Unknowns

- Q8 dimension predicates are folded into exact export flags; complete
  coverage stays bounded at 10 of 22 with `general_sota=false`.
- Q8 is single-thread only; four-thread Q4/Q8/Q10/Q12/Q14/Q15/Q19 remain
  future coverage work.
