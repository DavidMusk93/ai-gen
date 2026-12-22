---
id: "0009"
title: "Block pruning pays 1.7x on clustered data and nothing on unclustered -- and we lose to DuckDB there"
status: done
priority: P1
area: [codegen, data, measurement]
created: 2026-12-16
updated: 2026-12-16
target_gain: "Make predicates actually skip work, and stop reporting wins that a different data layout reverses"
compat: "Kernel ABI gains block_size/block_count/block_mins/block_maxs; the plan gains block_skip; the bench gains AIGEN_BLOCK_SKIP and AIGEN_BLOCK_STATS; the exporter gains --cluster."
---

## Summary

The previous rounds all scanned every row: the filter chose which rows to
aggregate, never which rows to *read*. This round adds block pruning, prices it,
and produces the least comfortable result so far.

| Layout (SF1, 6,001,215 rows)       | blocks that may match | prune off                    | prune on     | effect                |
| ---------------------------------- | --------------------: | ---------------------------: | -----------: | --------------------: |
| unclustered (row order = orderkey) | 100%                  | 77.4-79.4 ms (SF2, 12M rows) | 77.4-82.1 ms | none / slightly worse |
| clustered by `l_shipdate`          | 15.2%                 | 16.04 ms                     | **9.36 ms**  | **1.71x faster**      |

`q6_wide` (eight nested-expression aggregates behind the selective predicate) on
the clustered layout: 16.18 ms → 10.97 ms, **1.47x**.

Cross-engine on the same query (`q1_date`: one year of ship dates, six
aggregates):

| Dataset                    | ai-gen   | DuckDB 1.1.3 | ratio                |
| -------------------------- | -------: | -----------: | -------------------: |
| SF1 clustered by ship date | 9.30 ms  | 40.18 ms     | **4.32x faster**     |
| SF2 unclustered (12M rows) | 80.39 ms | 70.12 ms     | **0.87x -- we lose** |

The second row is the point of this note. On a selective predicate over an
unclustered layout, both engines scan everything, and DuckDB's filtered scan
plus aggregate is faster than the generated kernel's.

Reporting only the first row would have been a benchmark that measures the
data layout and calls it the kernel.

## Why pruning is worth nothing on the unclustered data

The diagnostic answers it before the kernel runs. `AIGEN_BLOCK_STATS=1` prints the
per-predicate block pass rate and the **conjunction** rate, because the kernel
evaluates the conjunction:

```text
unclustered SF1:  conjunction 100.0% of blocks
clustered SF1:    conjunction  15.2% of blocks
```

TPC-H `lineitem` is ordered by `orderkey`, and order dates are spread over
seven years, so a 1,024-row block covers nearly the whole date range: its
`[min,max]` overlaps any predicate.

Sorting by `l_shipdate` makes the same bounds discriminating, and the kernel
skips 85% of the blocks without touching a row.

| Predicate shape                      | Per-block bounds useful?                             |
| ------------------------------------ | ---------------------------------------------------- |
| clustered column, range predicate    | yes                                                  |
| uniform column (Q6's discount band)  | per-predicate rate 100%; the conjunction cannot skip |
| conjunction of clustered and uniform | no: the uniform conjunct neutralises the block test  |

That table is the reusable part: a block-pruned plan needs at least one predicate
whose blocks are actually separable, and an AND with a uniform predicate leaves
nothing to skip.

## Cost of the skeleton

On the unclustered layout the pruned loop is 0-4% *slower*: an extra loop level
and a per-block bound test that never rejects. Pruning is not free; it is worth
paying only where the diagnostic says most blocks will fail.

## Code targets

| Path                        | Role                                                                  |
| --------------------------- | --------------------------------------------------------------------- |
| `src/aigen_codegen.c`       | `emit_block_may_match`, `emit_loop_pruned` (block loop + row loop)    |
| `include/aigen_kernel.h`    | `block_size`, `block_count`, `block_mins[]`, `block_maxs[]`           |
| `include/aigen.h`           | `block_skip`, `aigen_block_bounds`, `aigen_block_selectivity`         |
| `src/aigen_data.c`          | bounds built at load time, per-predicate block selectivity            |
| `src/aigen_bench.c`         | `AIGEN_BLOCK_SKIP`, `AIGEN_BLOCK_STATS` (per-predicate + conjunction) |
| `src/aigen_plans.c`         | `q1_date`, `q6_wide`, `q6_wide_noprune`                               |
| `scripts/export_tpch.py`    | `--cluster <column>`                                                  |
| `scripts/compare_duckdb.py` | `--query q1_date`                                                     |

## Verification gates

| Gate                           | Proves                                                                   |
| ------------------------------ | ------------------------------------------------------------------------ |
| `make test` / `make test-filc` | plan validation and the reference aggregator                             |
| exactness                      | every pruned kernel matches the oracle on unclustered and clustered data |
| block stats                    | the printed conjunction rate predicts the measured pruning effect        |
| cross-engine                   | the same query, both engines, both layouts, including the loss           |

## Decision log

| Date       | Decision                                                                                                                                                                                                                                           |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-16 | Bounds are built at load time by the harness, not shipped in the file: the timed region stays a pure scan, and the manifest is the same thing a columnar engine prepares.                                                                          |
| 2026-12-16 | Print per-predicate *and* conjunction block selectivity. The per-predicate rates said 100% and the conjunction said 15.2%, which is exactly the pair that explains the kernel's behaviour.                                                         |
| 2026-12-16 | Report the unclustered loss (0.87x) next to the clustered win (4.32x). A benchmark that measures only the layout it likes is not a benchmark.                                                                                                      |
| 2026-12-16 | `block_skip` is a plan flag and `AIGEN_BLOCK_SKIP` a measurement knob, so pruning is priced per plan instead of assumed on.                                                                                                                        |
| 2026-12-16 | Next: a heavier multi-operator workload (join + aggregate + top-k) at SF1-SF2, because scan-and-aggregate has now been measured to its limits: 8 aggregates over 12M rows is 80 ms, which is not a "time sink" a real query plan would care about. |
