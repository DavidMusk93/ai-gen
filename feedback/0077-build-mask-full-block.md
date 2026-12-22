---
id: "0077"
title: "Bounds-free full-block build mask lowering: -6.2%/-5.7% single-thread, -1.1%/-2.1% four-thread Q3"
status: done
priority: P1
area: [join, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Emit the 32-row build mask as a compact bounds-free full-block vector compare with a scalar tail loop instead of per-lane bounded selects"
compat: "build_mask_fast requires build_mask and merge_clean; bench enables it with build_mask for sorted-merge admission; the previous bounded mask candidate remains selectable in the grid."
---

# Bounds-free build mask lowering

## Summary

Feedback 0075 introduced the branchless 32-row build mask, but inspected
assembly showed the lowering emitted a large unrolled body: every lane
carried an in-range comparison and a safe-row select, producing hundreds

of assembly lines and stack spills per 32-row block. Feedback 0076 had
already rejected probe-side row compaction (+13.8%), so this round stays on
the measured build-side cost and rewrites only the mask lowering:

- build blocks with at least 32 rows emit a bounds-free vector compare over
  contiguous rows (`merge.mask.full`), with no per-lane in-range check or safe
  row select;
- the final partial block enters a compact scalar tail loop (`merge.mask.tail`
  / `merge.mask.tail.lane`) that clamps lanes and runs at most once per worker;
- `build_mask_fast` is validated only together with `build_mask` and
  `merge_clean`; `aigen_join_bench` enables it for admitted sorted-merge plans
  and keeps the plain sorted-merge fallback.

The paired grids at the predeclared 1% margin show wins at both thread counts
(all arms exact and eligible):

| Scenario     | baseline ms | fast ms | vs baseline | relMAD baseline/fast | auto-plan                                              |
| ------------ | ----------: | ------: | ----------: | -------------------: | ------------------------------------------------------ |
| SF1 t1 cap1M | 25.888      | 24.286  | -6.19%      | 0.0051 / 0.0066      | carry `sorted_merge_buildmaskfast_c32_hoist`           |
| SF2 t1 cap4M | 56.226      | 53.034  | -5.68%      | 0.0013 / 0.0020      | carry `sorted_merge_buildmaskfast_c32_hoist`           |
| SF1 t4 cap2M | 9.691       | 9.587   | -1.07%      | 0.0161 / 0.0146      | carry `sorted_merge_parallel4_buildmaskfast_c32_hoist` |
| SF2 t4 cap4M | 19.570      | 19.164  | -2.07%      | 0.0039 / 0.0030      | carry `sorted_merge_parallel4_buildmaskfast_c32_hoist` |

The generated kernel assembly for SF1 drops from 844 to 381 lines; the
full-block mask body shrinks from roughly 570 to 110 assembly lines. The
generated object is 2904 bytes (single-thread) and 3000 bytes (parallel4),
down from 2984 and 3096.

## Architecture / Flow

```text
graph: flat
[build loop block at bi]
                         |
[remaining = b_end - bi >= 32?]
                         |
[full block: bounds-free 32-row vector mask]
                         |
[tail block: compact scalar loop for remaining rows]
                         |
[mask == 0? advance bi += 32; else ctz set bit]
                         |
[current_row = bi + bit; merge/group for passing row]
                         |
[paired grid: t1 -6.2%/-5.7%; t4 -1.1%/-2.1%]
```

## Code targets

| Target                                        | Change                                                                            |
| --------------------------------------------- | --------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | `build_mask_fast` flag                                                            |
| `src/aigen_join.c`                            | Require `build_mask` when `build_mask_fast` is set                                |
| `src/aigen_join_codegen.c`                    | `emit_build_block_mask`; full-block and tail blocks for bounds-free mask lowering |
| `src/aigen_join_bench.c`                      | Enable `build_mask_fast` with `build_mask` on sorted-merge admission              |
| `src/aigen_join_grid.c`                       | `build_mask_fast` grid field and single-thread/parallel4 fast candidates          |
| `tests/test_join_kernel.c`                    | Gate extended to 7 cases (fast single-thread and fast parallel4 exactness)        |
| `feedback/0076-probe-filter-rejected.md`      | Rejected probe-side prefilter evidence                                            |
| `docs/receipts/join-architecture-2026-12-18/` | `grid-maskfast-*.json` and `plan-maskfast-*.json`                                 |
| `feedback/0077-build-mask-full-block.md`      | This decision note                                                                |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: seven cases exact
  (1-partition, 4-partition, clean, build-mask, build-mask-fast, parallel4
  build-mask, parallel4 build-mask-fast), 1,500 groups each; the synthetic 3000
  build rows also exercise the 24-row tail block and the parallel window tail.
- Paired 21-round grids at SF1/SF2 t1 and t4, predeclared 1% margin: all arms
  exact/eligible, relMAD <= 0.0161, auto-plan carries the fast candidates.
- Final eight-scenario suite (`docs/receipts/tpch-suite-mask-fast-2026-12-18`):
  geometric-mean ratio 0.130930 (7.64x), eight wins, zero unresolved,
  `matches_tree: true`, worst ratio 0.346742; Q3 single-thread 25.039 ms SF1
  (0.346742) and 53.734 ms SF2 (0.340915), four-thread 9.215 ms SF1 (0.285808)
  and 18.946 ms SF2 (0.328207), all Q3 top-10 answers checked against DuckDB.
- Full repository gates rerun on the final source digest before merge.

## Decision log

| Observation                                                           | Decision                                                                             |
| --------------------------------------------------------------------- | ------------------------------------------------------------------------------------ |
| Probe-side prefilter measured +13.8% (feedback 0076)                  | Reject and revert probe filter; return to measured build-side cost                   |
| Old build-mask assembly has per-lane in-range checks and safe selects | Emit a separate bounds-free full-block path and a compact scalar tail loop           |
| Fast lowering wins t1 -6.19%/-5.68% and t4 -1.07%/-2.07%              | Promote `build_mask_fast` in bench admission and carry fast grid candidates in suite |
| Old bounded mask remains an explicit grid arm                         | Keep paired comparison reproducible; no regression in exactness or timed protocol    |
