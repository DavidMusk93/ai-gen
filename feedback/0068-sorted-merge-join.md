---
id: "0068"
title: "Sorted merge join: ordered-input admission gives dense output and large Q3 single-thread gains"
status: done
priority: P0
area: [join, algorithm, codegen, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Use verified key ordering instead of hashing to cut single-thread Q3 join time and table memory"
compat: "Plan gains sorted_merge; barrier validation rejects incompatible flags and admits ordered inputs only. Hash remains the fallback and AIGEN_JOIN_HASH=1 forces it."
---

# Sorted merge join

## Summary

Orders and lineitem in the TPC-H corpus are ordered on the join key: SF1
orders are strictly increasing 1..6,000,000, SF2 orders 1..12,000,000, and
lineitem is non-decreasing on the same key at both scales.

The plan now has a `sorted_merge` path admitted only when validation proves:

- build key strictly increasing across all build rows;
- probe key non-decreasing across all probe rows;
- passing build rows (after build predicates and nonzero-key rule) fit
  `table_capacity`;
- the plan is a plain full pipeline (no partitioning, bloom, batching,
  prefetch, epoch, radix or buffered build).

The kernel runs one two-pointer pass over build and probe, emits dense
groups in ascending key order with `groups_seen = out_count`, preserves
probe row order for floating-point accumulation, and emits every passing

build row even when its count is zero, matching the hash reference's group
set. The generated kernel is exact against the hash oracle on the synthetic
gates and real Q3 data.

Paired 21-round grids at the predeclared 1% margin (`JOIN_GRID_MARGIN=1`,
relMAD <= 10%):

| Scale / threads | adaptive hash ms | sorted merge ms | sorted+hoist ms | Decision                       |
| --------------- | ---------------: | --------------: | --------------: | ------------------------------ |
| SF1 t1 cap1M    | 48.278           | 28.249          | 27.151          | carried: sorted+hoist (-43.8%) |
| SF2 t1 cap4M    | 94.924           | 60.631          | 58.622          | carried: sorted+hoist (-38.2%) |

`auto_plan.py` carries `q3/sorted_merge_compact_c32_hoist/O3` at both scales
and drops the old adaptive hash baseline as 77.81% / 61.93% slower. The hoist
arm is about 3.7% / 3.3% faster than non-hoist, above the 1% floor.

DuckDB verification with the exact grid candidate (`compare_q3.py`,
11 alternating paired rounds, answer checked key-by-key):

| Scale | ai-gen ms | DuckDB ms | Ratio    | Exact answer |
| ----- | --------: | --------: | -------: | ------------ |
| SF1   | 27.282    | 73.937    | 0.368987 | yes          |
| SF2   | 58.134    | 154.970   | 0.375129 | yes          |

Promotion is admission-based in `aigen_join_bench`: after the plan is built,
validation tries `sorted_merge = 1`; if the input ordering/capacity admits
it, the plan uses sorted merge, otherwise the existing hash plan

remains. The data shape, not a query-name switch, decides.
`AIGEN_JOIN_HASH=1` forces the hash fallback for diagnostics.

Bench JSON records `sorted_merge`, and the hash fallback produces the
identical Q3 digest (`1a5431c4973bb867` at SF1) with
`mismatched_groups = 0`.

## Architecture / Flow

```text
graph: flat
[build key strictly increasing] + [probe key non-decreasing] + [passing rows <= capacity]
                                  |
                          [sorted_merge plan admission]
                                  |
      [two-pointer pass: advance probe < build key; match equal keys]
                                  |
      [dense slots 0..out-1: key, sums, count, carried; groups_seen = out]
                                  |
              [paired grid vs adaptive hash; DuckDB top-10 check]
                                  |
                  [bench auto-admits when validate succeeds; hash fallback]
```

`include/aigen_join.h` adds `sorted_merge`; `src/aigen_join.c` adds
`validate_sorted_merge` plus forbidden-combination checks;
`src/aigen_join_codegen.c` adds `emit_sorted_merge`, which emits the

full-pass loop directly from entry without the hash build/probe/count
blocks.

`src/aigen_join_grid.c` adds `sorted_merge_compact_c32` and
`sorted_merge_compact_c32_hoist` candidates and records `sorted_merge` in
the receipt.

`tests/test_join_kernel.c` adds an `AIGEN_GATE_SORTED_MERGE=1` gate that
checks admission and rejects partitioned plans, then compares the dense
result with the hash reference. `Makefile` runs the gate in `test-lane`.

`scripts/compare_q3.py` maps sorted-merge candidates to one worker and
propagates the flag into `engine_config`.

## Code targets

| Target                                        | Change                                                                                       |
| --------------------------------------------- | -------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | `sorted_merge` plan flag                                                                     |
| `src/aigen_join.c`                            | Monotonicity, capacity and plain-plan admission validation                                   |
| `src/aigen_join_codegen.c`                    | Dense two-pointer merge codegen, carry/count/compact layout support                          |
| `src/aigen_join_grid.c`                       | Two sorted-merge candidates and receipt field                                                |
| `src/aigen_join_bench.c`                      | Ordered-input auto admission, `AIGEN_JOIN_HASH` override, JSON field, skip fused phase split |
| `scripts/compare_q3.py`                       | Sorted-merge worker count and engine flag propagation                                        |
| `tests/test_join_kernel.c`, `Makefile`        | Sorted-merge admission/correctness gate                                                      |
| `docs/receipts/join-architecture-2026-12-18/` | SF1/SF2 grids, auto-plan decisions and DuckDB candidate comparisons                          |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: 1,500 groups exact
  against the hash reference; partitioned sorted_merge plan rejected by
  validation.
- Grid receipts: all three arms exact and eligible with relMAD <= 0.017.
- `AIGEN_JOIN_HASH=1` fallback digest equals the admitted sorted-merge digest.
- Full repository gates (`make test`, `make test-filc`, `make test-asan`,
  `make test-lane`, `make check-policy`, `make verify`, `make lint-docs`,
  `scripts/check-public-tree.py`) are required before commit; final eight-scenario
  suite is rerun after all join directions complete.

## Decision log

| Observation                                                       | Decision                                                                            |
| ----------------------------------------------------------------- | ----------------------------------------------------------------------------------- |
| Real orders/lineitem keys are ordered at both scales              | Implement sorted merge as an admitted algorithm path, with hash fallback            |
| Sorted merge beats adaptive hash by 43.8% / 38.2% in paired grids | Promote via admission in bench; keep hash fallback and `AIGEN_JOIN_HASH` diagnostic |
| Hoist pointers adds 3.7% / 3.3% over non-hoist sorted merge       | Carry hoist in the promoted sorted-merge candidate                                  |
| Validation cannot prove ordering from schema alone                | Scan keys and passing build rows in validation; rejection falls back to hash        |
| Dense output uses slot 0..out-1 and `groups_seen = out_count`     | Grid exactness and bench densification compare by key, so layout remains valid      |
