---
id: "0130"
title: "auto-bench/auto-plan module boundary plus TPC-H Q22 coverage 16/22 -> 17/22"
status: done
priority: P1
area: [tpch, coverage, q22, auto-bench, auto-plan, hardware-metrics, modeling]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Put workload data and hardware metrics in auto-bench and cost model/evaluation plus optimize-or-extend decisions in auto-plan, then extend complete TPC-H coverage with Q22 using a row-local closure and seven-group country build"
compat: "Adds auto-bench workload/perf metric header and receipt fields, auto-plan hardware models and extension next_action, Q22 exporter/plan/formatter/compare/tests, and refreshes 36-scenario suite plus Parquet receipts at the new digest; coverage becomes 17/22 bounded with general_sota=false."
---

# auto-bench/auto-plan module boundary plus TPC-H Q22 coverage

## Summary

The previous loop relied on the agent remembering to collect data, run
hardware counters and model headroom by hand. This round makes that boundary
explicit in code:

- `include/aigen_autobench_metrics.h` and the C benches own workload feature
  collection and perf hardware counters (cycles, instructions, branch misses,
  cache misses, enabled/running validity), and every join receipt now carries
  the raw `workload` and `hardware` facts;
- `scripts/auto_plan.py` owns hardware normalization, cycle/time model
  evaluation and the explicit `next_action` contract (`extend_coverage` when
  no measured above-margin lever exists, with an uncovered-query catalog);
- Q22 is implemented as the next extension: the exporter folds the country
  list, global average balance threshold and no-1993-orders anti-join into a
  row-local `c_q22_qualifies` flag, seven country codes build the sorted-merge
  groups, and the generic kernel computes COUNT and SUM balance cents.

Coverage grows from 16 of 22 to 17 of 22 complete TPC-H queries with two new
scale scenarios (36 scenarios total), still bounded-specialized-suite with
`general_sota=false`.

### Exploration 1 (accepted): module ownership and hardware facts

- Auto-bench now records raw hardware counters around one untimed profile pass
  after paired timing; PMU setup is outside latency samples. The workload
  struct records build/probe rows, groups, joined rows, attempts, predicate
  counts and flags, so auto-plan no longer guesses these facts.
- Auto-plan derives only normalized models from those facts: per-probe-row
  cycles/instructions/branch/cache misses, IPC, effective GHz, build passing
  ratio, join ratio and grid runner-up cycle/time residual.
- The suite decision contract returns `extend_coverage` only when the model
  has no measured above-margin optimization candidate, and names the next
  uncovered query from the capability catalog instead of relying on memory.

### Exploration 2 (accepted): Q22 is the lowest-cost remaining coverage

- Q22's standard shape is a single-table customer scan with a scalar AVG
  threshold and NOT EXISTS orders anti-join plus seven country groups. The
  existing join kernel can execute it once the row-local closure and raw
  customer/orders mirrors exist; it needs no new kernel opcode.
- SF1 has 7 country groups, 150,000 customer rows and 8,031 qualifying
  customer rows; SF2 has 300,000 customer rows and 16,219 qualifying rows.
- Export keeps raw `q22_customer` and `q22_orders` Parquet mirrors for the
  standard DuckDB Q22 SQL oracle, while the kernel input carries only the two
  flags and exact balance cents.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: auto-bench (measurement + hardware metrics)              |
| work / perf: workload rows, selectivities, cycles, instructions |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: auto-plan (models + evaluation + next action)            |
| normalized cost models; >1% lever or extend_coverage(q9 next)   |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: Q22 generic sparse/dense sorted-merge kernel             |
| 7 country groups; COUNT + exact balance cents; raw mirrors      |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                 | Change                                                                |
| ------------------------------------------------------ | --------------------------------------------------------------------- |
| `include/aigen_autobench_metrics.h`                    | Auto-bench workload and 4-event hardware metric collector             |
| `src/aigen_autobench.c` / `src/aigen_join_bench.c`     | Emit workload/profile and hardware facts without timing perturbation  |
| `scripts/compare_q*.py`                                | Propagate workload and hardware facts into comparison receipts        |
| `scripts/auto_plan.py`                                 | Hardware model, cycle/time residual and coverage/next_action decision |
| `scripts/export_tpch.py`                               | Q22 country/customer exports and raw customer/orders mirrors          |
| `src/aigen_join_bench.c`                               | Q22 plan, formatter and dispatch with COUNT + SUM cents               |
| `scripts/compare_q22.py` / `tests/test_compare_q22.py` | Standard Q22 SQL oracle, parser, exact cents guards                   |
| `docs/receipts/tpch-suite-q22-2026-12-22/`             | Refreshed 36-scenario suite and manifest                              |
| `docs/receipts/parquet-q22-refresh-2026-12-22/`        | Refreshed Parquet read/write/grid receipts at the same digest         |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools` and `test-suite-tools`; local `lint-docs`,
  `lint-public`, `code-lint` on changed source files and `mr-lint`.
- Changed-line coverage: 98/107 executable changed C lines (91.59%) in src/aigen_join_bench.c and src/aigen_autobench.c via gcov over Q22, q19 legacy and auto-bench profile paths; new include/aigen_autobench_metrics.h covers 82/98 executable lines with unavailable/multiplexed fallback branches explicit; Python guards pass.
- Q22 exact answers against standard DuckDB SQL at SF1 and SF2; refreshed
  suite zero unresolved and source digest bound; Parquet receipts refreshed.

## Decision log

| Observation                                                      | Decision                                                                    |
| ---------------------------------------------------------------- | --------------------------------------------------------------------------- |
| Agent repeatedly recollected workload and hardware facts by hand | Auto-bench emits raw workload and perf hardware fields in all join receipts |
| Model needs normalized cost facts and a clear stop rule          | Auto-plan derives row-normalized counters and emits next_action             |
| Q22 needs only a row-local closure and seven group rows          | Implement Q22 via generic COUNT+SUM kernel with standard-SQL mirror oracle  |
| Other uncovered TPC-H queries need missing shapes                | Keep extension catalog ordered: q9 next, then q16/q21/q20/q2 with reasons   |

## Results

Refreshed suite at digest
`47644bf9e410319086e4076cc4d4e04c584705273bdecb8f4479673be36ed0a6`: 36
scenarios, zero unresolved, 17 complete queries, geometric-mean ratio

0.080748 (12.38x), 36 wins, worst 0.399288; auto-plan
next_action=`extend_coverage` (q9) with 34 scenarios carrying hardware
counters and 0 measured above-margin candidates.

Q22 suite receipts are 0.168/0.361 ms vs DuckDB 29.009/57.300 ms (ratios
0.005787/0.006309), groups 7/7, joined rows 8031/16219; exact answers are
13:1102:833707270 17:1077:804994729 18:1207:909296115 23:1126:846404532

29:1195:898727890 30:1164:870896851 31:1160:859068948 and 13:2179:1643012314
17:2283:1712660876 18:2430:1824080446 23:2276:1710523375 29:2346:1755020747
30:2368:1774973656 31:2337:1738414102.

Parquet read receipts are 28.234/56.950 ms (ratios 0.233127/0.256080); write
compare are 123.383/256.221 ms (ratios 0.278337/0.286150). `general_sota`
stays false.

## Remaining Unknowns

- The uncovered catalog explains why Q2, Q9, Q16, Q20 and Q21 remain: each
  needs an admitted new shape (argmin with supplier attributes, nation-year
  composite grouping, anti-join distinct part counting, nested threshold with
  supplier output, or EXISTS plus NOT EXISTS late-delivery presence). They are
  capability work, not impossible; q9 is next by the auto-plan extension order.
- Hardware metrics are diagnostic facts and do not replace paired timing or
  exactness gates; unavailable/multiplexed counters stay explicit.
- Coverage remains bounded at 17 of 22 with `general_sota=false`; Q22 is
  single-thread and Q3 keeps the separate four-thread scenario.
