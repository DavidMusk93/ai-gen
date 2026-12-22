---
id: "0088"
title: "Full three-table Q3: exact dense customer mktsegment semi-join"
status: done
priority: P1
area: [join, multi-table, codegen, perf, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Move TPC-H Q3 past the two-table boundary by executing the customer mktsegment semi-join before the orders/lineitem sorted merge, with exact reference and DuckDB answer gates"
compat: "Two-table hash and sorted-merge protocols are unchanged when plan.semi_filter is zero. Full Q3 adds an optional exact dense semi-join membership set applied in the sorted-merge build mask and carries a timed semi phase in the bench; corpus exports stay local in .tmp."
---

# Full three-table Q3: exact dense customer mktsegment semi-join

## Summary

TPC-H Q3 has a third input that the measured two-table arm left out:
`customer.c_mktsegment = 'BUILDING'` semi-joined with `orders.o_custkey`.

This round adds that bounded multi-table execution path without changing the
two-table kernel or grid protocol:

- `scripts/export_tpch.py` now exports `orders(o_orderkey, o_custkey,
  o_orderdate, o_shippriority)` and `customer(c_custkey, c_mktsegment)` in the
  container format and Parquet via `--full-orders-out/--full-orders-parquet` and
  `--customer-out/--customer-parquet`.  The customer segment stays the shared
  first-byte i8 convention used by lineitem VARCHAR columns.
- `aigen_join_semi_prepare/fill/release` builds an exact dense membership bitset
  over the qualifying inner `c_custkey` range.  `aigen_join_reference_semi`
  applies it in the hash oracle; the generated sorted-merge kernel applies the
  same `o_custkey` membership test in its build mask (vector full-block path,
  scalar tail and scalar/no-mask fallbacks).  The two-table path leaves
  `semi_filter = 0` and never reads the extra io fields.
- `aigen_join_bench --customer ...` prepares the segment membership, rebuilds it
  at the start of each timed round, checks kernel groups against the
  semi-aware reference and reports join-only, semi-only and total medians.
  `scripts/compare_q3.py --customer ... --customer-parquet ...` executes the
  full three-table SQL against DuckDB, checks the top-10 answer key by key and
  compares the total (semi phase plus kernel) against DuckDB.

Full Q3 results on the pinned core-16 host (LLVM 14.0.6, DuckDB 2.0.1, 11
paired rounds, 1% margin):

| Scenario       | semi key range | semi phase | join kernel | ai-gen total | DuckDB    | ratio    | speedup | groups / joined  |
| -------------- | -------------: | ---------: | ----------: | -----------: | --------: | -------: | ------: | ---------------: |
| Q3 full SF1 t1 | 149,998        | 0.532 ms   | 12.000 ms   | 12.451 ms    | 48.835 ms | 0.254958 | 3.92x   | 146,996 / 30,538 |
| Q3 full SF2 t1 | 299,996        | 1.077 ms   | 24.342 ms   | 25.261 ms    | 96.506 ms | 0.261755 | 3.82x   | 294,143 / 61,366 |

Both receipts are exact (`mismatched_groups = 0`, top-10 answer checked
against DuckDB, `eligible = true`, quiet host verified).

The first generic scalar semi fill measured 1.19 ms at SF1 and 2.33 ms at
SF2; a typed single-predicate fast path cut that phase to 0.53 ms and 1.08
ms.

The semi filter reduces the merge input from 726,663 to 146,996 groups at
SF1 and from 1,455,819 to 294,143 at SF2 while the probe scan still reads
all 6.0M/12.0M lineitem rows.

The suite manifest
`docs/receipts/tpch-suite-fullq3-2026-12-19/manifest.json` refreshes the
eight two-table scenarios on the same source digest and adds the two full Q3

scenarios.

`scripts/auto_plan.py --suite` reports zero unresolved items,
`matches_tree: true`, 10 wins, worst 0.261755, geometric mean 0.108860
(9.19x), and verdict **bounded-specialized-suite** with

`general_sota = false`.

The original eight-scenario two-table subset is unchanged within noise:
geometric mean 0.087708 (11.40x) versus 0.087523 (11.43x) in 0085; Q3 t1
moves from 13.641/27.251 ms to 13.614/27.194 ms and t4 measures

3.542/7.020 ms. Q3 is still not marked complete across every scenario
because four-thread Q3 has no customer semi-join arm yet, and complete TPC-H
coverage remains 3 of 22 query shapes.

## Architecture / Flow

```text
graph: flat
[orders(o_orderkey, o_custkey, o_orderdate, o_shippriority) + customer(c_custkey, c_mktsegment)]
                         |
[exact dense semi membership prepare/fill over qualifying c_custkey range]  (timed)
                         |
[orders/lineitem sorted-merge build mask: o_orderdate AND semi(o_custkey)]
                         |
[probe l_shipdate, per-order revenue/count aggregation, top-10]
                         |
[kernel groups == semi-aware reference; top-10 answer == DuckDB full SQL]
                         |
[two-table protocol: semi_filter == 0, existing clear/grid receipts unchanged]
```

## Code targets

| Target                                        | Change                                                                                                                                        |
| --------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | Semi plan/io/layout fields, `aigen_join_semi` API and `aigen_join_reference_semi` declaration                                                 |
| `src/aigen_join.c`                            | Dense membership prepare/fill/release with typed single-predicate fast path; validation and semi-aware reference oracle                       |
| `src/aigen_join_codegen.c`                    | Emit semi key membership tests in vector full-block, scalar tail and scalar build-mask/build loops; preserve build-mask phi predecessor block |
| `src/aigen_join_bench.c`                      | `--customer`/`--customer-segment` full Q3 mode, timed semi phase, total median, exactness against semi reference, safe grid refusal           |
| `scripts/export_tpch.py`                      | Full orders (with `o_custkey`) and customer binary/Parquet exports; `--out` no longer required when exporting only full-Q3 tables             |
| `scripts/compare_q3.py`                       | Full three-table SQL, customer table load, customer args, total-vs-DuckDB pairing, semi metadata in receipts                                  |
| `tests/test_join.c`                           | Semi predicate variants (i8/i32/f64/conjunctive), reference filtering, missing-set and validation refusals                                    |
| `tests/test_join_kernel.c`                    | Sorted gate adds plain and blockpass single/parallel4 semi cases (26 exact cases)                                                             |
| `tests/test_compare_q3.py`                    | Query/parameter binding guard for the full three-table SQL                                                                                    |
| `docs/receipts/tpch-suite-fullq3-2026-12-19/` | Refreshed 8-scenario receipts, 2 full-Q3 receipts, manifest and suite auto-plan                                                               |
| `feedback/0088-full-q3-semi-join.md`          | This note                                                                                                                                     |

## Verification gates

- `./build/test_join`: 2 exact cases including i8/i32/f64/conjunctive semi
  predicates and refusal paths.
- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: 26 exact cases including
  `sorted_merge_semi` (`751` groups), `sorted_merge_parallel4_semi`,
  `sorted_merge_fused_vec_blockpass_semi` and its parallel4 arm.
- Full-Q3 SF1/SF2 bench: `mismatched_groups = 0`; top-10 answers checked
  against DuckDB full SQL; receipts eligible and quiet-host verified.
- Suite auto-plan: 10 scenarios, 0 unresolved, `matches_tree: true`,
  geometric mean 0.108860 (9.19x), `bounded-specialized-suite`,
  `general_sota = false`.
- Repository gates (`make verify test`, `test-filc`, `check-policy`, `test-asan`,
  `test-lane`, suite tools, docs lint, public tree) pass before merge.

## Decision log

| Observation                                                                               | Decision                                                                                             |
| ----------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| Q3 coverage stopped at two tables while customer `mktsegment` is a cheap dimension filter | Add an exact dense semi-join membership phase rather than a new three-input kernel ABI               |
| Sparse, filtered build rows still flow through the existing sorted merge                  | Apply membership in the build mask/tail/scalar loops and keep the two-table kernel/grid untouched    |
| Generic scalar semi fill cost 1.19/2.33 ms                                                | Add typed single-predicate scan paths; semi phase drops to 0.530/1.078 ms                            |
| Full Q3 SF1/SF2 total 12.451/25.261 ms versus DuckDB 48.835/96.506 ms                     | Keep the dense membership filter; full Q3 wins 3.92x/3.82x with exact answers                        |
| Two-table t1/t4 numbers stay within noise and 8-scenario geomean is 0.087708              | Treat the semi path as additive; keep existing two-table protocol and receipts structure             |
| Four-thread grid has no semi filter arm yet                                               | Leave Q3 not fully complete across scenarios; document parallel full Q3 as the next multi-table step |

## Remaining Unknowns

- Four-thread full Q3 needs the grid candidate harness to carry the semi
  membership set (or fuse customer membership construction into the parallel
  kernel), so Q3 cannot yet be marked complete across all suite scenarios.
- The semi membership rebuild is still a scalar scan (0.53 ms SF1, 1.08 ms SF2);
  it is currently 4-9% of total time and is a candidate for vectorization or
  reuse if a plan shares the dimension filter across rounds.
- The merge position chain remains the kernel limiter from 0087; reducing build
  groups fivefold helps, but probe scan and skip/match latency still dominate.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
