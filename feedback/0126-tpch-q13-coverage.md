---
id: "0126"
title: "TPC-H coverage 14/22 -> 15/22: Q13 zero-count LEFT JOIN distribution and per-case dynamic admission"
status: done
priority: P1
area: [tpch, join, coverage, q13, left-join, dynamic-admission]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Use measured suite/perf evidence to decide no new above-floor single-variable optimization remains, then extend complete coverage with Q13 via dense all-customer sorted-merge groups and a per-case dynamic path contrast with Q5"
compat: "Adds Q13 exports, plan/formatter, compare_q13 and tests; refreshes 32-scenario and Parquet receipts; coverage becomes 15/22 bounded with general_sota=false."
---

# TPC-H coverage 14/22 -> 15/22: Q13 zero-count LEFT JOIN distribution and per-case dynamic admission

## Summary

After 0125 the suite has 30 scenarios and 14 complete TPC-H queries, with
Q18 cycles already 5.88% lower from 0124 deferred accumulation, Q12 below
the 1% floor at 0.74%, and Q10/Q8/Q14 negative diagnostics

5.2%/5.2%/2.2%. There is no new modeled single-variable candidate above the
predeclared 1% floor, so this round extends coverage rather than forcing a
micro-optimization.

Q13 is the LEFT OUTER JOIN order-count distribution over customer and orders
with `o_comment NOT LIKE '%special%requests%'`.

The generic sorted-merge kernel already emits one dense group per passing
build row even when no probe row matches; using all customers as the build
side and `o_qualifies` as the probe predicate yields exact zero-count

groups with a COUNT aggregate. The formatter folds the per-customer counts
into the `c_count:custdist` histogram and sorts by `custdist` descending
then `c_count` descending.

### Exploration 1 (accepted): data/model-driven choice before optimization

- 0124 final Q18 perf counters: cycles 102.7M -> 96.7M (5.88%), instructions
  154.6M -> 147.1M; paired grid Q4/Q18/Q15 won 19.64%/4.85%/1.94%, Q12
  0.74% stayed below the 1% floor, and Q10/Q8/Q14 diagnostic arms regressed
  5.2%/5.2%/2.2%.
- Rule adopted: inspect measured counters and the analytic model first; if a
  single-variable candidate is predicted above 1% implement it, otherwise
  extend scenario coverage. This round has no new above-floor candidate, so
  the action is a scenario extension.
- Strategy is dynamic and per case: no global policy is claimed. Q5 (build
  selectivity 3.07%) auto-selects sparse `probe_skip_block=16` without
  `defer_group_accum`; Q13 has 100% build selectivity and ~10x joined-row to
  group density, so the same admission selects dense skip/match masks and
  enables deferred group count accumulation.

### Exploration 2 (accepted): Q13 data facts and dynamic plan

- SF1: 150,000 customers, 1,500,000 orders, 1,483,918 qualifying orders;
  standard Q13 returns 42 count buckets and 50,005 customers with zero
  qualifying orders. SF2: 300,000 customers, 3,000,000 orders, 2,967,659
  qualifying orders; standard Q13 returns 41 buckets and 100,004 zero-count
  customers.
- `scripts/export_tpch.py` adds `--q13-customer-out`, `--q13-orders-out` and
  raw `--q13-orders-parquet`: customer keys cluster by `c_custkey`, orders
  cluster by `o_custkey, o_orderkey` with `o_qualifies` encoded as i32.
- `src/aigen_join_bench.c` adds `q13_plan` (COUNT aggregate, probe
  `o_qualifies == 1`, zero carried columns) and `format_q13_answer`
  (histogram fold and deterministic descending sort); no Q13 kernel special
  case is added.
- `scripts/compare_q13.py` runs standard Q13 LEFT OUTER JOIN SQL over raw
  Parquet mirrors and checks every bucket against DuckDB.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: data/model decision before code                          |
| Q18 -5.88%; Q12 below 1%; Q10/Q8/Q14 negative; no new >1% lever |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: per-case dynamic sorted-merge admission                  |
| Q5 sparse block16 vs Q13 dense skip/match + deferred COUNT      |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: Q13 dense zero-count groups and histogram oracle         |
| 150k/300k customer groups; 42/41 buckets; general_sota false    |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                 | Change                                                         |
| ------------------------------------------------------ | -------------------------------------------------------------- |
| `scripts/export_tpch.py`                               | Q13 customer/order derived exports and raw orders mirror       |
| `src/aigen_join_bench.c`                               | Q13 COUNT plan, zero-count group histogram formatter, dispatch |
| `scripts/compare_q13.py`                               | standard LEFT OUTER JOIN Q13 DuckDB comparison                 |
| `tests/test_compare_q13.py`, `tests/test_auto_plan.py` | parser, SQL shape and suite guards                             |
| `docs/receipts/tpch-suite-q13-2026-12-22/`             | refreshed 32-scenario suite, manifest and auto-plan            |
| `docs/receipts/parquet-q13-refresh-2026-12-22/`        | refreshed Parquet read/write/grid receipts                     |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools` and `test-suite-tools` pass; local `lint-docs` and
  `lint-public` pass; `code-lint` passes on every changed source file;
  `mr-lint` accepts the review body.
- Changed-line coverage: 61/66 executable changed C lines (92.42%) in src/aigen_join_bench.c via gcov over Q13 SF1/SF2; Python guards pass.

## Decision log

| Observation                                                          | Decision                                                                                       |
| -------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| Post-0125 model has no new predicted >1% single-variable candidate   | Extend coverage with Q13 instead of forcing a micro-change                                     |
| Sorted merge already emits dense groups for every passing build row  | Use all customers as build and COUNT probe rows; zero-count groups express LEFT JOIN naturally |
| Q13 has 100% build selectivity and dense joined rows                 | Reuse existing dynamic admission; observed defer + dense mask path, contrasting Q5 sparse path |
| Q13 answer is 42/41 buckets with 50,005/100,004 zero-count customers | Formatter histogram must include count 0 and exact descending order                            |

## Results

Q13 paired receipts at digest `c7a9339e1272d01fc2ce18e84fba7a52074038dd6e3260f47611719f852c7868`:

| Scenario | ai-gen kernel | DuckDB     | ratio    | speedup | groups | joined rows | buckets |
| -------- | ------------: | ---------: | -------: | ------: | -----: | ----------: | ------: |
| SF1      | 3.559 ms      | 179.834 ms | 0.019790 | 50.53x  | 150000 | 1483918     | 42      |
| SF2      | 7.052 ms      | 385.647 ms | 0.018286 | 54.69x  | 300000 | 2967659     | 41      |

The refreshed 32-scenario suite has zero unresolved items, 15 complete
queries, geometric-mean ratio 0.110797 (9.03x), 32 wins and worst case
0.398887.

Parquet read receipts are 28.308/56.656 ms (ratios 0.234303/0.253492); write
compare receipts are 125.909/264.003 ms (ratios 0.280685/0.289339).
`general_sota` stays false.

## Remaining Unknowns

- Q13 is single-thread; four-thread Q4/Q5/Q7/Q8/Q10/Q11/Q12/Q13/Q14/Q15/Q18/Q19
  remain future coverage work.
- The histogram formatter is outside kernel timing for all join queries in
  this suite; DuckDB baseline times the full SQL including aggregation/sort.
- Complete coverage remains bounded at 15 of 22 with `general_sota=false`.
