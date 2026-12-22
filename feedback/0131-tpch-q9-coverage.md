---
id: "0131"
title: "TPC-H coverage 17/22 -> 18/22: Q9 nation-year grouping with exact profit atoms"
status: done
priority: P1
area: [tpch, coverage, q9, composite-group, exactness]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Follow the 0130 auto-plan model decision (zero above-margin optimization candidates, next_action extend_coverage q9), add Q9 via exported nation-rank/year group keys and exact scale-10000 profit atoms, and promote only after exact DuckDB comparison and full suite/Parquet refresh"
compat: "Adds Q9 exporter group/lineitem/raw mirrors, q9_plan formatter dispatch, compare_q9 and guards, auto-plan registration; refreshes 38-scenario suite and Parquet receipts; coverage becomes 18/22 bounded with general_sota=false."
---

# TPC-H coverage 17/22 -> 18/22: Q9 nation-year grouping

## Summary

The 0130 suite hardware model reports zero measured above-margin
optimization candidates and sets `next_action=extend_coverage(q9)`, so this
round extends coverage rather than forcing a low-confidence

micro-optimization. Q9 groups profit by supplier nation and order year over
six tables with a green-part filter.

Export computes 175 nation-rank/year group keys and exact scale-10000 profit
atoms for lineitem rows; the generic sorted-merge SUM kernel joins the group
build to the probe rows and the formatter emits nation rank,

year and exact atoms. Raw six-table Parquet mirrors stay standard-SQL
verifiable.

The refreshed suite has 38 scenarios and 18 of 22 complete TPC-H queries with
zero unresolved, still bounded-specialized-suite and `general_sota=false`.
The suite plan's next action advances to `extend_coverage(q16)`.

### Exploration 1 (accepted): auto-plan says extend q9

- The 0130 suite plan has 36 scenarios, zero unresolved, 34 scenarios with
  hardware counters, 30 with workload features, zero measured above-margin
  candidates, and `next_action=extend_coverage(q9)` with q9 first in the
  capability catalog.
- Q9's missing shape is a composite group key independent of the join key:
  supplier nation name order and order year. Exporting a 25-nation by 7-year
  group table and keying lineitems by the same composite key gives the generic
  sorted-merge kernel dense groups without a query-specific kernel.

### Exploration 2 (accepted): Q9 export and exactness

- Export ranks the 25 TPC-H nation names lexicographically and encodes
  `g_q9_key = 1 + nation_rank * 8 + (1998 - o_year)`, so ascending key order is
  nation ascending and year descending; formatter decodes `rank:year:atoms`.
- Lineitem export joins orders, part, supplier and partsupp once over the raw
  mirror, sets `l_q9_green` for `p_name LIKE '%green%'`, and computes profit
  atoms as `round(extendedprice*100)*(100-round(discount*100)) -
  round(supplycost*100)*round(quantity*100)`. The kernel filters
  `l_q9_green == 1`, joins 175 build groups, and sums atoms.
- SF1 and SF2 compare receipts match the standard DuckDB six-table Q9 query
  exactly on every nation/year group; raw mirrors remain the oracle source.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: raw TPC-H mirrors (DuckDB standard Q9 oracle)            |
| part, supplier, lineitem, partsupp, orders, nation              |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: Q9 exporter closure                                      |
| 175 nation-rank/year keys; green flag; scale-10000 profit atoms |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: generic sorted-merge SUM kernel                          |
| build 175 groups; probe lineitem green flag; exact group sums   |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                               | Change                                                                |
| ---------------------------------------------------- | --------------------------------------------------------------------- |
| `scripts/export_tpch.py`                             | Q9 group keys, lineitem green/profit atoms and six raw mirrors        |
| `scripts/compare_q9.py` / `tests/test_compare_q9.py` | Standard six-table Q9 SQL, signed atom parser and exact guards        |
| `src/aigen_join_bench.c`                             | Q9 plan, formatter, dispatch, query validation and customer rejection |
| `scripts/auto_plan.py` / `tests/test_auto_plan.py`   | Register compare_q9 answer/tool contract                              |
| `docs/receipts/tpch-suite-q9-2026-12-22/`            | Refreshed 38-scenario suite, manifest and model plan                  |
| `docs/receipts/parquet-q9-refresh-2026-12-22/`       | Refreshed Parquet read/write receipts at the same digest              |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools`, `test-suite-tools`; local `lint-docs`, `lint-public`,
  `code-lint` on changed source files and `mr-lint`.
- Changed-line coverage: 55/55 executable changed C lines (100.00%) in src/aigen_join_bench.c via gcov over the Q9 SF1 kernel pass plus the usage guard; Python guards pass.
- Q9 exact against standard DuckDB SQL at SF1/SF2; suite zero unresolved and
  source digest bound; Parquet receipts refreshed.

## Decision log

| Observation                                                 | Decision                                                                |
| ----------------------------------------------------------- | ----------------------------------------------------------------------- |
| 0130 auto-plan found no measured >1% optimization candidate | Extend coverage with the first catalog query q9                         |
| Q9 needs nation-year groups distinct from the raw join key  | Export 175 composite group keys; generic sorted-merge SUM consumes them |
| Profit has four decimal places                              | Use exact scale-10000 integer atoms and signed formatter/parser         |
| Raw six-table SQL remains the independent oracle            | Export dedicated raw Parquet mirrors; DuckDB executes standard Q9 query |

## Results

Refreshed suite at digest
`c057def1b09bce17aef8f5a259ca9f070054965ebd7d996bae04062c69766623`: 38
scenarios, zero unresolved, 18 complete queries, geometric-mean ratio

0.079101 (12.64x), 38 wins, worst 0.405606; auto-plan
next_action=`extend_coverage` (q16) with 36 scenarios carrying hardware
counters and 0 measured above-margin candidates.

Q9 suite receipts are 9.674/19.528 ms vs DuckDB 177.433/375.849 ms (ratios
0.054524/0.051958), groups 175/175, joined rows 319404/651847, digest
`0aef9a798927eaf3`/`0f1ed418113a69cb`; all 175 nation/year groups match

the standard six-table DuckDB SQL exactly. Parquet read receipts are
28.485/57.190 ms (ratios 0.233700/0.255987); write compare are
128.613/256.717 ms (ratios 0.284602/0.283366). `general_sota` stays false.

## Remaining Unknowns

- The remaining four uncovered queries are capability gaps after Q9: Q16
  needs anti-join distinct-part counting, Q21 needs EXISTS and NOT EXISTS
  late-delivery presence, Q20 needs a nested threshold with supplier output,
  and Q2 needs per-part argmin with deterministic supplier attributes.
- Q9's exported profit atoms are fixed to the TPC-H predicate and arithmetic
  shape; changing the query's discount/price expressions requires a new export
  closure and raw mirror check.
- Coverage remains bounded at 18 of 22 with `general_sota=false`; Q9 is
  single-thread and Q3 keeps its four-thread scenario.
