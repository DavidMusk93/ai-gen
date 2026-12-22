---
id: "0073"
title: "Key-range parallel sorted merge: -54% Q3 four-thread, superseding two-level hash at t4"
status: done
priority: P0
area: [join, parallel, algorithm, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Partition ordered join work by build-row key windows so four workers merge disjoint key ranges into dense table slices"
compat: "sorted_merge now admits partition_count > 1 with per-window capacity validation; single-thread behaviour is unchanged. Four-thread suite runner switches to sorted_merge_parallel4_c32_hoist."
---

# Key-range parallel sorted merge

## Summary

The single-thread sorted merge (feedback 0068) already beat the hash kernel
by about 1.8x, and the four-thread Q3 arm was still paying hash-table random
access through the two-level layout (feedback 0069).

This round parallelizes sorted merge by key range:

- each worker owns a contiguous raw build-row window
  `[build_rows*p/P, build_rows*(p+1)/P)` so every build row (and every passing
  group) belongs to exactly one worker;
- because both key columns are validated as ordered, `raw_first = build_key[b_begin]`
  and `raw_last = build_key[b_end-1]` bound the worker's key range; two binary
  searches on the sorted probe key column compute the lower/upper probe bounds
  in O(log probe_rows), and the worker merges only that probe window;
- each worker writes its dense output slots `0..out-1` into the grid's already
  partitioned table slice (`io.keys + partition * capacity/P` for keys/sums/counts/carried),
  so no output offset coordination or merge pass is needed;
- `groups_seen` is not written in parallel mode because the field is shared;
  grid exactness reads the disjoint slices directly;
- validation now checks per-window passing build rows against the table slice
  capacity (not the total against full capacity), and still requires strictly
  increasing build keys, non-decreasing probe keys, and no hash/batch/bloom/
  partitioning-incompatible flags.

Paired 21-round grids at four threads (cores 16-19, predeclared 1% margin,
relMAD <= 10%):

| Scale  | two-level hash ms | parallel sorted merge ms | Delta   | auto-plan decision                       |
| ------ | ----------------: | -----------------------: | ------: | ---------------------------------------- |
| SF1 t4 | 22.190            | 10.185                   | -54.10% | carry `sorted_merge_parallel4_c32_hoist` |
| SF2 t4 | 46.173            | 20.377                   | -55.89% | carry `sorted_merge_parallel4_c32_hoist` |

All arms are exact and eligible (relMAD 0.019 / 0.005). The four-thread
suite runner now uses `sorted_merge_parallel4_c32_hoist`; the single-thread
arm keeps the admitted sorted-merge benchmark path.

The two-level hash implementation and its receipts remain in the tree as a
measured fallback/candidate for unordered inputs, but it is superseded at
the t4 sorted-merge scenario.

## Architecture / Flow

```text
graph: flat
[validated: build key strictly increasing, probe key non-decreasing]
                         |
[worker p owns raw build rows b_begin..b_end and dense slice p]
                         |
[binary search probe key: lower_bound(raw_first), upper_bound(raw_last)]
                         |
[merge worker's build window with its probe window; emit dense groups in slice p]
                         |
[paired t4 grid: two-level 22.190/46.173 ms vs parallel merge 10.185/20.377 ms]
                         |
[auto-plan carries sorted_merge_parallel4_c32_hoist; suite rerun uses it]
```

`emit_sorted_merge` in `src/aigen_join_codegen.c` now emits `merge.bounds`
and `merge.bounds.keys` blocks plus `emit_probe_bound` binary searches when
`partition_count > 1`; the build loop starts at `b_begin`, ends at

`b_end`, and all probe loops bound by `probe_high`. The single-thread path
stays the same except for the shared start/done plumbing. `src/aigen_join.c`
admits partitioned sorted merge with per-window capacity checks.

`src/aigen_join_grid.c` adds `sorted_merge_parallel4_c32_hoist`;
`scripts/compare_q3.py` maps `sorted_merge_parallel[24]` to the matching
worker count; `tests/test_join_kernel.c` runs the sorted-merge gate at both

1 and 4 partitions.

## Code targets

| Target                                        | Change                                                                       |
| --------------------------------------------- | ---------------------------------------------------------------------------- |
| `src/aigen_join.c`                            | Partitioned sorted-merge validation and per-window capacity check            |
| `src/aigen_join_codegen.c`                    | Worker build/probe windows, binary search helper, slice-local dense output   |
| `src/aigen_join_grid.c`                       | `sorted_merge_parallel4_c32_hoist` candidate and receipt data                |
| `scripts/compare_q3.py`                       | Parallel sorted-merge worker parsing for candidate alignment                 |
| `tests/test_join_kernel.c`                    | Sorted-merge gate extended to 4-partition parallel path                      |
| `feedback/0073-parallel-key-range-merge.md`   | This decision note                                                           |
| `docs/receipts/join-architecture-2026-12-18/` | `grid-smp-t4-sf1.json`, `grid-smp-t4-sf2.json`, auto-plan and suite receipts |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: both 1-partition and
  4-partition sorted merge are exact against the hash reference (1,500 groups
  each); incompatible runtime filter is rejected by validation.
- Paired t4 grids: both arms exact/eligible, relMAD <= 0.019, auto-plan carries
  parallel sorted merge at SF1 and SF2.
- Final eight-scenario suite: geometric-mean ratio 0.136721 (7.31x), eight
  wins, zero unresolved, `matches_tree: true`, worst ratio 0.347230; Q3 t4 arms
  measure 9.808 ms SF1 (ratio 0.299697) and 20.167 ms SF2 (0.347230), both
  answer-checked against DuckDB.
- Full repository gates (`make test`, `make test-lane`, `make test-filc`,
  `make test-asan`, `make test-suite-tools`, `make test-flow-tools`,
  `make check-policy`, `make verify`, `make release-flow`, md-lint,
  public-tree) and final eight-scenario suite rerun before commit; Q3 top-10
  answers checked against DuckDB for the parallel candidate.

## Decision log

| Observation                                                             | Decision                                                                                       |
| ----------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| Two-level hash at t4 still pays random table access                     | Parallelize sorted merge by contiguous build-row key windows instead of adding more hash       |
| Raw build row windows must produce every passing group exactly once     | Validate per-window passing rows <= slice capacity; each worker owns disjoint output slice     |
| Probe keys are non-decreasing, so each worker's probe range is a search | Emit O(log n) lower/upper binary search per worker inside the kernel; no stored index          |
| Parallel sorted merge wins t4 by 54.1% / 55.9% at SF1/SF2               | Switch four-thread suite arm to `sorted_merge_parallel4_c32_hoist`; keep two-level as fallback |
| Single-thread sorted merge remains 27.151/58.622 ms                     | Keep t1 bench admission path unchanged; no regression risk in single-thread path               |
