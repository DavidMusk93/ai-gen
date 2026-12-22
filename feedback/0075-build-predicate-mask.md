---
id: "0075"
title: "Build-predicate 32-row mask compaction: -2.6% single-thread, -4.6% four-thread Q3"
status: done
priority: P1
area: [join, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Replace the unpredictable per-build-row predicate branch with a branchless 32-row passing mask and set-bit iteration"
compat: "build_mask requires sorted_merge and merge_clean (nonzero build keys); bench enables it for sorted-merge admission when the plan has build predicates, with plain sorted-merge fallback."
---

# Build-predicate mask compaction

## Summary

Feedback 0074 established from perf counters that the single-thread sorted
merge loop was branch-bound (2.02M branch misses per SF1 kernel) and that
the build predicate (`o_orderdate < cutoff`) passes about half the

rows, so its branch is intrinsically hard to predict. This round replaces
that branch with block compaction in the generated kernel:

- each build block of 32 rows computes a 32-bit passing mask branchlessly
  (clamped by `b_end` and ANDed with the existing build predicates);
- the kernel walks set bits with `llvm.cttz.i64`, clearing the low bit after
  each group, and only executes the merge/group path for passing rows;
- validation requires sorted merge + clean admission (nonzero keys); the mask
  is evaluated per worker, so both single-thread and key-range parallel paths
  use it.

Paired 21-round grids (predeclared 1% margin, all arms exact/eligible):

| Scenario     | baseline ms | clean ms | build-mask ms | vs clean | auto-plan                                          |
| ------------ | ----------: | -------: | ------------: | -------: | -------------------------------------------------- |
| SF1 t1 cap1M | 27.128 old  | 26.428   | 25.741        | -2.60%   | carry `sorted_merge_buildmask_c32_hoist`           |
| SF2 t1 cap4M | 58.405 old  | 57.145   | 55.961        | -2.07%   | carry `sorted_merge_buildmask_c32_hoist`           |
| SF1 t4 cap2M | 10.207 old  | 10.403   | 9.736         | -6.41%   | carry `sorted_merge_parallel4_buildmask_c32_hoist` |
| SF2 t4 cap4M | 20.247 old  | 20.548   | 19.537        | -4.92%   | carry `sorted_merge_parallel4_buildmask_c32_hoist` |

Against the previous non-clean parallel champion, build-mask wins **-4.61%**
(SF1 t4) and **-3.51%** (SF2 t4), reversing the clean parallel regression
(+1.3-1.5%) that feedback 0074 rejected.

The single-thread path also improves by -2.60% / -2.07% over clean alone.

## Architecture / Flow

```text
graph: flat
[build block base bi: 32 rows]
                         |
[branchless 32-bit mask: in_range & build predicates]
                         |
[mask == 0? advance bi += 32; else ctz bit]
                         |
[current_row = bi + bit; clear low bit]
                         |
[merge/group for passing row; loop mask or advance block]
                         |
[paired grid: t1 -2.6%/-2.1%; t4 -4.6%/-3.5% vs old parallel]
```

## Code targets

| Target                                        | Change                                                                         |
| --------------------------------------------- | ------------------------------------------------------------------------------ |
| `include/aigen_join.h`                        | `build_mask` flag                                                              |
| `src/aigen_join.c`                            | Require `merge_clean` with `build_mask`                                        |
| `src/aigen_join_codegen.c`                    | Mask blocks (`mask.loop`, `mask.body`, `mask.advance`), `current_row` plumbing |
| `src/aigen_join_bench.c`                      | Auto-enable build mask when sorted-merge admission has build predicates        |
| `src/aigen_join_grid.c`                       | `sorted_merge_buildmask_c32_hoist` and parallel4 build-mask candidates         |
| `tests/test_join_kernel.c`                    | Gate extended to single-thread and 4-partition build-mask exactness (5 cases)  |
| `feedback/0075-build-predicate-mask.md`       | This decision note                                                             |
| `docs/receipts/join-architecture-2026-12-18/` | `grid-buildmask-*.json` and auto-plan decisions                                |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: five cases exact
  (1-partition, 4-partition, clean, build-mask, parallel4 build-mask), 1,500
  groups each.
- Paired 21-round grids at SF1/SF2 t1 and t4: exact/eligible, relMAD <= 0.034.
- Final eight-scenario suite with build-mask admission: geometric-mean ratio
  0.133841 (7.47x), eight wins, zero unresolved, `matches_tree: true`, worst
  ratio 0.368373; Q3 single-thread arms measure 26.564 ms SF1 (0.368373) and
  56.763 ms SF2 (0.359834), four-thread 9.475 ms SF1 (0.299015) and 19.396 ms
  SF2 (0.331554), all Q3 top-10 answers checked against DuckDB.
- Full repository gates (`make test`, `make test-lane`, `make test-filc`,
  `make test-asan`, `make test-suite-tools`, `make test-flow-tools`,
  `make check-policy`, `make verify`, `make release-flow`, md-lint,
  public-tree).

## Decision log

| Observation                                                       | Decision                                                                                  |
| ----------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| Build predicate branch passes ~48% of rows, unpredictable         | Compact passing rows with branchless 32-row mask + ctz instead of per-row branch          |
| Mask requires nonzero build keys and clean merge semantics        | Validate `build_mask` only with `merge_clean`; bench falls back to plain sorted merge     |
| Mask wins t1 -2.60%/-2.07% over clean and t4 -4.61%/-3.51%        | Promote build mask for both t1 and parallel4; supersede old parallel champion             |
| Clean parallel alone lost 1.3-1.5% while build-mask parallel wins | Keep the per-scenario auto-plan discipline: mask pays for clean's dead-work removal at t4 |
