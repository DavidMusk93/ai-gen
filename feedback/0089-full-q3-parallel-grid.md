---
id: "0089"
title: "Parallel full three-table Q3 through the semi-aware grid"
status: done
priority: P1
area: [join, multi-table, grid, suite, perf]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Close the four-thread full-Q3 gap by carrying the exact customer semi-join phase through the parallel grid candidate harness and the DuckDB comparison"
compat: "The original aigen_join_grid wrapper stays unchanged for two-table grids. A semi-aware entry point accepts a prepared membership set and a timed fill phase; hash-path candidates are rejected when semi_filter is set, and the complete-Q3 suite replaces Q3 two-table rows while the 0088 two-table receipts remain archived."
---

# Parallel full three-table Q3 through the semi-aware grid

## Summary

Round 0088 implemented full three-table TPC-H Q3 only in the single-thread
bench.

Four-thread Q3 still used the grid candidate harness, which did not carry
the customer membership set and therefore could not run full Q3.

This round wires the semi-join phase through the grid without changing the
two-table grid contract:

- `aigen_join_grid_semi` accepts an `aigen_join_semi_phase` (inner dataset, key
  column, predicates and prepared membership set). The old `aigen_join_grid`
  wrapper passes `NULL` and behaves as before.
- `prepare` rejects hash-path candidates when `semi_filter` is set, validates
  sorted-merge plans with the semi key, and passes `semi_key`, `semi_bits`,
  `semi_key_min` and `semi_key_count` to every partition's io. The grid oracle
  uses `aigen_join_reference_semi`.
- Each timed candidate visit rebuilds the membership bits before running the
  kernel, so the grid candidate median includes the customer semi-join phase,
  matching the single-thread bench's total median and DuckDB's full SQL.
- Grid receipts record `semi_filter`, `semi_key_count` and the per-candidate
  semi flag; `compare_q3.py` now allows `--kernel-candidate` with full Q3 and
  reports the grid candidate total alongside the DuckDB answer check.
- `JOIN_GRID_ONLY` name buffers were enlarged from 64/256 to 256/2048 bytes:
  the long promoted four-thread candidate name was truncated, selecting five
  prefix-sharing candidates instead of isolating the requested one.

The complete-Q3 suite manifest
`docs/receipts/tpch-suite-fullq3-complete-2026-12-19/manifest.json` has
eight scenarios: Q1/Q6 at both scales, and full three-table Q3 at SF1/SF2

with both single-thread and four-thread arms. All Q3 scenarios now include
the customer `mktsegment` semi-join and are marked TPC-H complete for the
three represented queries.

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup | notes                                                       |
| -------------- | ------------: | -----------: | -------: | ------: | ----------------------------------------------------------- |
| Q3 full SF1 t1 | 12.497 ms     | 49.854 ms    | 0.250679 | 3.99x   | semi 0.549 ms, join 11.969 ms; 146,996 groups / 30,538 rows |
| Q3 full SF2 t1 | 25.558 ms     | 98.234 ms    | 0.260172 | 3.84x   | semi 1.109 ms, join 24.424 ms; 294,143 groups / 61,366 rows |
| Q3 full SF1 t4 | 3.809 ms      | 21.609 ms    | 0.176260 | 5.67x   | grid candidate total includes timed semi rebuild; exact     |
| Q3 full SF2 t4 | 7.524 ms      | 38.385 ms    | 0.196021 | 5.10x   | grid candidate total includes timed semi rebuild; exact     |
| Q1 SF1         | 5.856 ms      | 251.237 ms   | 0.023309 | 42.9x   | complete single-table                                       |
| Q1 SF2         | 11.615 ms     | 490.834 ms   | 0.023663 | 42.3x   | complete single-table                                       |
| Q6 SF1         | 2.934 ms      | 24.063 ms    | 0.121913 | 8.20x   | exact sum/count                                             |
| Q6 SF2         | 5.927 ms      | 46.829 ms    | 0.126567 | 7.90x   | exact sum/count                                             |

`scripts/auto_plan.py --suite` validates all eight receipts, zero
unresolved, `matches_tree: true` at source digest
`fa6933ea094a3759b6ab243a669f1b5af63e4c89ea6afc7fa5a5ad477a27c72f`, eight

wins, geometric mean 0.108480 (9.22x), worst 0.260172. The verdict remains
**bounded-specialized-suite**, with `complete_tpch_queries = [q1, q3, q6]`
(3 of 22) and `general_sota = false`.

Four-thread full Q3 scales 3.28x (SF1) and 3.40x (SF2) over its
single-thread full-Q3 arm, and beats DuckDB by 5.67x/5.10x because DuckDB's
full SQL scales only about 2.3x on the same four cores.

The archived 0088 two-table suite remains at
`docs/receipts/tpch-suite-fullq3-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[orders + lineitem + customer(c_custkey, c_mktsegment)]
   |-- single-thread: bench --customer, semi fill timed with kernel
   |-- four-thread: grid candidate + aigen_join_semi_phase
   |      each timed visit: rebuild semi bits -> 4 slot-range workers -> kernel
   |      oracle: aigen_join_reference_semi; hash candidates rejected with semi
   '-- DuckDB full three-table SQL, top-10 answer checked key by key
                         |
[8-scenario complete-Q3 suite: Q1/Q6 + full Q3 t1/t4 at SF1/SF2]
                         |
[auto_plan: 0 unresolved, matches_tree, complete_tpch_queries=[q1,q3,q6]]
```

## Code targets

| Target                                                 | Change                                                                                                       |
| ------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------ |
| `include/aigen_join.h`                                 | `aigen_join_semi_phase` and `aigen_join_grid_semi` API while keeping `aigen_join_grid` wrapper               |
| `src/aigen_join_grid.c`                                | Semi-aware prepare/io/reference/timed fill, semi rejection for hash candidates, receipt fields, name buffers |
| `src/aigen_join_bench.c`                               | Grid branch builds the semi phase and calls `aigen_join_grid_semi`; cleanup releases the membership set      |
| `scripts/compare_q3.py`                                | Allows full-Q3 grid candidates, propagates semi/total/grid fields, adds semi timing to grid boundary text    |
| `docs/receipts/tpch-suite-fullq3-complete-2026-12-19/` | Eight complete-Q3 suite receipts, manifest and suite auto-plan                                               |
| `feedback/0089-full-q3-parallel-grid.md`               | This note                                                                                                    |

## Verification gates

- Full-Q3 t4 grid candidate receipts: exact against the semi-aware reference,
  top-10 answer checked against DuckDB, `timed_protocol_verified: true`,
  quiet-host eligible, 11 paired rounds.
- Complete-Q3 suite auto-plan: 8 scenarios, 0 unresolved, `matches_tree: true`,
  geomean 0.108480 (9.22x), 8 wins, complete queries `[q1, q3, q6]`,
  `bounded-specialized-suite`, `general_sota=false`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                               | Decision                                                                                          |
| ------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------- |
| Four-thread Q3 grid had no semi membership set                            | Add `aigen_join_grid_semi` with a timed semi phase; keep old wrapper for two-table grids          |
| Hash candidates cannot carry the sorted-merge semi key test               | Reject non-sorted candidates when `semi_filter` is set instead of compiling an unfiltered kernel  |
| Grid candidate medians must align with single-thread total and DuckDB SQL | Rebuild the semi membership bits inside each timed visit before `run_candidate`                   |
| `JOIN_GRID_ONLY` truncated long candidate names to 64-byte needles        | Enlarge name buffers; verify a single grid candidate is compiled and timed                        |
| Full Q3 t4 3.809/7.524 ms vs DuckDB 21.609/38.385 ms                      | Mark full Q3 complete at both scales/threads; suite geomean 9.22x, 3 of 22 queries                |
| Two-table optimization receipts still matter historically                 | Keep `tpch-suite-fullq3-2026-12-19` untouched; new suite covers only complete three-table Q3 rows |

## Remaining Unknowns

- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
- The semi membership rebuild is still scalar (about 0.54/1.11 ms at t1); it is
  now measured in both t1 and t4, and could be fused into the kernel or shared
  across dimensions in a future round.
- Four-thread full Q3 still runs the promoted parallel sorted-merge candidate;
  no full-Q3 candidate sweep has been run yet to compare semi-aware variants
  (e.g. skipping broadcast of semi checks to every block or combining date and
  semi masks).
- The merge position chain remains the single-thread limiter from 0087; full
  Q3 reduces build groups fivefold but probe scan remains 6M/12M lineitem rows.
