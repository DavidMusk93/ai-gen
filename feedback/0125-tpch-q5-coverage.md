---
id: "0125"
title: "TPC-H coverage 13/22 -> 14/22: Q5 Asia revenue via composite order-nation key and sparse dynamic admission"
status: done
priority: P1
area: [tpch, join, coverage, q5, composite-key, exactness]
created: 2026-12-21
updated: 2026-12-21
target_gain: "After 0124, verify headroom from counters/model; with no new above-floor single-variable lever, extend complete TPC-H coverage with Q5 six-table Asia 1994 revenue using a composite sorted-merge key"
compat: "Adds Q5 exports, plan/formatter, compare_q5 and tests; refreshes 30-scenario and Parquet receipts; coverage becomes 14/22 bounded with general_sota=false."
---

# TPC-H coverage 13/22 -> 14/22: Q5 Asia revenue via composite order-nation key

## Summary

After 0124, deferred group accumulation already removed the modeled RMW term
for admitted sorted-merge shapes: Q18 cycles fell 102.7M -> 96.7M (5.88%),
Q4/Q18/Q15 paired grids cleared the 1% floor, Q12 stayed below it

at 0.74%, and Q10/Q8/Q14 diagnostics regressed 5.2%/5.2%/2.2%. No remaining
single-variable candidate in the model predicts a confident above-floor gain
without a new approach, so this round extends coverage with Q5.

Q5 is a six-table query over customer, orders, lineitem, supplier, nation
and region restricted to ASIA customers and shipments in 1994.

The plan encodes the customer-nation = supplier-nation condition directly in
a composite sorted-merge key `orderkey * 32 + nationkey`: orders are
filtered to ASIA in 1994, lineitems are ordered by orderkey and supplier

nation, and exact scale-10000 revenue atoms are summed per (order, nation)
and folded by the low five-bit nation code in the formatter.

Because only 46,008 of 1,500,000 SF1 orders pass the build predicates
(3.07%), the existing dynamic admission selects the sparse skip-block native
path (`probe_skip_block=16`, binary tail, match prefetch) instead of

the dense mask path.

### Exploration 1 (accepted): post-0124 model and data check

- Q18 final perf counters: 102.7M -> 96.7M cycles, 154.6M -> 147.1M
  instructions, branch-misses 1.329M -> 1.334M; paired Q18/Q4/Q15 wins were
  4.85%/19.64%/1.94%, Q12 only 0.74% below the 1% floor.
- Negative single-arm shape screens in 0124 were Q10 +5.2%, Q8 +5.2%, Q14
  +2.2%; those shapes remain excluded by admission.
- Decision: no new modeled above-floor single-variable optimization is
  available in this round; extend coverage instead, preserving all negative
  evidence and admission boundaries.

### Exploration 2 (accepted): Q5 composite-key dynamic plan

- Data facts: final paired DuckDB Q5 medians are 55.370 ms SF1 and 106.685 ms
  SF2. SF1 Q5 has 46,008 passing build groups (3.07% of 1,500,000 orders) and
  7,243 joined rows over 6,001,215 probe rows; SF2 has 91,368 groups (3.05% of
  3,000,000 orders) and 14,666 joined rows over 11,997,996 probe rows.
- `scripts/export_tpch.py` adds `--q5-orders-out` and `--q5-lineitem-out`:
  orders carry `o_join_key`, orderdate and ASIA flag; lineitem carries
  `l_join_key` and exact `l_revenue_atoms`, sorted by orderkey, supplier
  nation, suppkey and linenumber.
- `src/aigen_join_bench.c` adds `q5_plan` and `format_q5_answer`; the single
  SUM kernel stays generic and the formatter folds nation groups without
  changing the timed kernel path.
- `scripts/compare_q5.py` runs the standard six-table Q5 SQL over raw Parquet
  mirrors and checks every nation revenue atom against exact DuckDB DECIMAL.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0124 data/model headroom check                      |
| Q18 cycles -5.88%; no new >1% single-variable candidate         |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: Q5 composite sorted-merge key                            |
| orderkey*32+nation; ASIA+1994 build filter; sparse skip-block   |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact six-table oracle and bounded suite                 |
| 30 scenarios; 14 complete queries; general_sota false           |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                | Change                                              |
| ----------------------------------------------------- | --------------------------------------------------- |
| `scripts/export_tpch.py`                              | Q5 composite-key orders/lineitem exports            |
| `src/aigen_join_bench.c`                              | Q5 plan, answer formatter, dispatch                 |
| `scripts/compare_q5.py`                               | standard six-table Q5 SQL comparison                |
| `tests/test_compare_q5.py`, `tests/test_auto_plan.py` | parser, suite tool and auto-plan guards             |
| `docs/receipts/tpch-suite-q5-2026-12-21/`             | refreshed 30-scenario suite, manifest and auto-plan |
| `docs/receipts/parquet-q5-refresh-2026-12-21/`        | refreshed Parquet read/write/grid receipts          |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools` and `test-suite-tools` pass; local `lint-docs` and
  `lint-public` pass; `code-lint` passes on every changed source file;
  `mr-lint` accepts the review body.
- Changed-line coverage: 56/63 executable changed C lines (88.89%) in src/aigen_join_bench.c via gcov over Q5 SF1/SF2; Python guards pass.

## Decision log

| Observation                                                      | Decision                                                                |
| ---------------------------------------------------------------- | ----------------------------------------------------------------------- |
| Post-0124 model has no new above-floor single-variable candidate | Extend coverage with Q5                                                 |
| Q5 passing build selectivity is about 3%                         | Reuse existing low-selectivity sparse admission; no kernel special case |
| Composite key makes customer/supplier nation equality exact      | Group per (order, nation), fold exact atoms by nation in formatter      |
| Six-table Q5 answer has five ASIA nations at both scales         | Keep exact DuckDB DECIMAL comparison and bounded 14/22 coverage         |

## Results

Q5 paired receipts at digest `8c6cb7e7ac88ff0060a0d9a3817d95249a137c3592162253b05400e9a89e3d15`:

| Scenario | ai-gen kernel | DuckDB     | ratio    | speedup | groups | joined rows | exact |
| -------- | ------------: | ---------: | -------: | ------: | -----: | ----------: | ----- |
| SF1      | 3.447 ms      | 55.370 ms  | 0.062255 | 16.06x  | 46008  | 7243        | yes   |
| SF2      | 8.270 ms      | 106.685 ms | 0.077521 | 12.90x  | 91368  | 14666       | yes   |

The refreshed 30-scenario suite has zero unresolved items, 14 complete
queries, geometric-mean ratio 0.125708 (7.95x), 30 wins and worst case
0.398255.

Parquet read receipts are 28.315/60.384 ms (ratios 0.233967/0.262315); write
compare receipts are 125.853/259.121 ms (ratios 0.279113/0.285060).
`general_sota` stays false.

## Remaining Unknowns

- Q5 is single-thread; four-thread Q4/Q5/Q7/Q8/Q10/Q11/Q12/Q14/Q15/Q18/Q19
  remain future coverage work.
- Q5 uses the sparse skip-block native path by dynamic admission; a future
  shape with a looser date range may prefer a different admitted path.
- Complete coverage stays bounded at 14 of 22 with `general_sota=false`.
