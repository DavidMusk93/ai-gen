---
id: "0072"
title: "Multi-table TPC-H direction: DPsub-style cost-based join order planner and honest coverage boundary"
status: done
priority: P1
area: [join, planner, multi-table, research]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Put the first multi-table lever in code: subset DP join order with physical algorithm choice and closed-form cost model"
compat: "New development tool scripts/join_order.py and tests; no kernel or measured-path change. Multi-table execution and corpus extension remain future work."
---

# Multi-table TPC-H and cost-based join order

## Summary

The suite still covers only 3 of 22 TPC-H queries and one two-table join
shape, so `general_sota` remains false.

ClickHouse 26.11 uses a DPsub cost-based join optimizer, and the algorithm
family around it (hash, parallel_hash, grace_hash, full_sorting_merge,
partial_merge, direct) shows that multi-way join order and physical

algorithm choice are first-class decisions. Following the fidx rule of
writing the closed-form model before coding the executor, this iteration
adds a reusable development planner:

- `scripts/join_order.py` reads a JSON statistics document (table rows, filter
  selectivity, optional ordered join-key columns, join edges with selectivity);
- it validates connectivity, positive rows and selectivities in `(0,1]`;
- subset DP enumerates bushy partitions (`left_bits < right_bits` symmetry
  break), computes `out_card = max(1, left_card * right_card * join_selectivity)`,
  and chooses between `hash` (build smaller, probe larger) and `sorted_merge`
  (only when both join keys are admitted as ordered) using normalized row-cost
  coefficients calibrated from the measured SF1 Q3 shape;
- output is a deterministic plan tree with cost, cardinality and signature.

`tests/test_join_order.py` covers ordered Q3 choosing `sorted_merge`,
unordered Q3 choosing `hash`, a three-way star using bushy DP to isolate the
expensive lineitem scan behind a filtered dimension join,

disconnected-graph rejection, and selectivity bound rejection.
`scripts/join_order.py` is wired into `make test-suite-tools`.

The model receipt `docs/receipts/join-architecture-2026-12-18/join-order-model.json`
contains:

| Query                        | Model signature / decision                                                         | Model cardinality | Status                                              |
| ---------------------------- | ---------------------------------------------------------------------------------- | ----------------: | --------------------------------------------------- |
| Q3 (measured SF1 stats)      | `sorted_merge(scan:lineitem,scan:orders)`, cost 1,577,308.8 units                  | 151,291           | Matches the promoted sorted-merge path from 0068    |
| Q5 (illustrative SF1 stats)  | bushy `hash` order over customer/orders/lineitem/supplier/nation, cost 3,444,124.7 | 2,282             | Planning estimate only; no ai-gen Q5 execution yet  |
| Q10 (illustrative SF1 stats) | bushy `hash` order over nation/customer/orders/lineitem, cost 221,261.8            | 1,825.6           | Planning estimate only; no ai-gen Q10 execution yet |

The Q5/Q10 rows are explicitly labeled estimates in the receipt and are not
benchmark receipts. They demonstrate the cost model and join-order search, not
a measured multi-table engine.

## What remains for multi-table execution

| Gap                                            | Concrete next step                                                                                                                                             |
| ---------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| No customer/part/supplier/nation corpus export | Extend `scripts/export_tpch.py` with `export_orders_customer` etc. using DuckDB dbgen at SF1/SF2; keep corpus local in `.tmp/`                                 |
| Kernel ABI accepts two inputs only             | Add a bounded 3-way intermediate pipeline (materialize filtered dimension join or support join chaining) with exactness gate                                   |
| Planner is offline/analyze-only                | Feed planner decisions into a multi-table compare harness and record plan choice + answer check against DuckDB                                                 |
| Suite coverage boundary                        | Only after executed multi-table receipts land may the suite add scenarios; until then `general_sota` stays false and verdict stays `bounded-specialized-suite` |

## Architecture / Flow

```text
graph: flat
[stats JSON: tables, rows, selectivity, ordered keys, join edges]
                              |
              [validate connectivity and bounds]
                              |
       [subset DP: bushy partitions; hash vs sorted_merge]
                              |
       [cost, cardinality, deterministic plan signature]
                              |
   [Q3 model matches promoted sorted_merge; Q5/Q10 are estimates only]
                              |
   [next: export multi-table corpus + bounded 3-way pipeline + compare]
```

## Code targets

| Target                                                             | Change                                                                        |
| ------------------------------------------------------------------ | ----------------------------------------------------------------------------- |
| `scripts/join_order.py`                                            | DPsub-style subset DP, validation, hash/sorted-merge physical cost model, CLI |
| `tests/test_join_order.py`                                         | Five planner tests including bushy three-way and rejection paths              |
| `Makefile`                                                         | `test-suite-tools` runs `tests/test_join_order.py`                            |
| `docs/receipts/join-architecture-2026-12-18/join-order-model.json` | Q3 measured-stat model plus labeled Q5/Q10 planning estimates                 |
| `feedback/0072-multi-table-join-order.md`                          | This boundary and plan note                                                   |

## Verification gates

- `python3 tests/test_join_order.py` passes all five tests.
- `make test-suite-tools` includes the planner tests.
- Q3 modeled decision matches the measured 0068 sorted-merge promotion; Q5/Q10
  entries are labeled planning estimates and never enter suite receipts or SOTA
  claims.
- Full repository gates before commit; final suite rerun after all join changes.

## Decision log

| Observation                                                             | Decision                                                                                    |
| ----------------------------------------------------------------------- | ------------------------------------------------------------------------------------------- |
| Multi-table order and algorithm choice are the next architectural lever | Implement DPsub-style cost planner in Python development tooling first                      |
| fidx experience says closed-form cost model before code                 | Calibrate normalized hash/merge coefficients from measured Q3; expose cost model in receipt |
| Three-way star test exposes bushy benefit over naive left-deep          | Keep full subset DP with symmetry break and deterministic tie-break                         |
| No multi-table corpus or executor receipts exist yet                    | Label Q5/Q10 as planning estimates; keep general_sota false and list concrete next steps    |
