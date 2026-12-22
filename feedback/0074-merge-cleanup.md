---
id: "0074"
title: "Sorted merge first-principles pass: perf split, rejected block/vector cursors, and 2% dead-work cleanup"
status: done
priority: P1
area: [join, algorithm, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Find the real sorted-merge cost from counters and assembly, reject ineffective cursor rewrites, and remove dead per-group work"
compat: "Plan gains merge_clean; bench tries clean admission first when build keys are nonzero and falls back to plain sorted merge. Four-thread suite keeps the faster non-clean parallel candidate."
---

# Sorted merge first-principles pass

## Summary

Single-thread Q3 sorted merge was 27.1 ms at SF1 and 58.1 ms at SF2
(the dominant part of the 27.8/59.1 ms suite arms). Before changing code, kernel
counters and the generated assembly were used to split the cost:

- predicate extremes: build predicate-only scan (`--build-cutoff-days 0`, zero
  passing build rows) = **1.75 ms**; probe predicate forced all-false = **24.78 ms**
  vs **26.82 ms** standard, so probe predicate + sum accumulation is only ~2.0 ms;
- kernel-only counter slope (40/80 loop difference, SF1): **79.6M cycles**,
  **70.7M instructions**, **23.2M branches**, **2.02M branch misses (8.7%)**,
  0.67M cache misses per kernel. The generated loop is already tight scalar code
  (~10 instructions per probe row); the remaining cost is almost entirely the
  probe-key merge cursor and its loop-exit mispredictions plus group writes.

Three independent cursor rewrites were measured and rejected before the cleanup
round (3-round smoke grids, all exact; archived in task scratch):

| Candidate                            | baseline ms | candidate ms | Delta   | Why rejected                                                           |
| ------------------------------------ | ----------: | -----------: | ------: | ---------------------------------------------------------------------- |
| four-row all-count skip              | 27.091      | 31.122       | +14.88% | 4 loads/selects per block over-read boundary rows                      |
| four-row peek skip (`p+3` lookahead) | 27.242      | 29.183       | +7.13%  | average skipped gap is only ~4.3 rows; extra branch on exit            |
| fused bounds/key condition           | 27.324      | 29.212       | +6.91%  | select/and added ~5 instructions/row; branch misses barely moved       |
| 4-wide vector cursor (SSE2)          | 27.033      | 33.852       | +25.22% | per-key block setup and run loops cost more than the tight scalar loop |

The profitable change was removing work the scalar assembly actually paid:

- validation for `merge_clean` guarantees no build key is 0, so the per-build-row
  `key != 0` sentinel branch is omitted (1.5M rows per SF1 run);
- group initialization no longer zero-fills carried slots `0..carried_count-1`
  that are immediately overwritten by the carried columns (for Q3 carried_count
  equals `AIGEN_JOIN_MAX_CARRIED`, removing two dead stores per group);
- `aigen_join_bench` tries the clean sorted-merge admission first and falls back
  to plain sorted merge if a build key is zero.

Formal 21-round grids at the predeclared 1% margin (all exact/eligible):

| Scenario     | old merge ms | clean ms | Delta  | auto-plan decision                      |
| ------------ | -----------: | -------: | -----: | --------------------------------------- |
| SF1 t1 cap1M | 27.128       | 26.509   | -2.28% | carry `sorted_merge_clean_c32_hoist`    |
| SF2 t1 cap4M | 58.405       | 57.278   | -1.93% | carry `sorted_merge_clean_c32_hoist`    |
| SF1 t4 cap2M | 10.080       | 10.226   | +1.45% | keep `sorted_merge_parallel4_c32_hoist` |
| SF2 t4 cap4M | 20.259       | 20.522   | +1.30% | keep `sorted_merge_parallel4_c32_hoist` |

The cleanup is promoted for single-thread admission; four-thread keeps the
non-clean parallel candidate because the paired receipts show a ~1.3-1.5%
loss there (likely scheduled around the larger worker-table write

contention). The sorted-merge gate now checks three paths: 1 partition, 4
partitions, and the clean 1-partition path.

## Architecture / Flow

```text
graph: flat
[perf counters + predicate extremes + generated assembly]
                         |
        [reject block/fused/vector: extra instructions/over-read]
                         |
        [remove dead per-group work: key-zero branch, carried zeros]
                         |
[paired 21-round grid: t1 -2.3%/-1.9%; t4 +1.3-1.5%]
                         |
[bench admits clean for t1; t4 keeps old parallel candidate]
```

## Code targets

| Target                                        | Change                                                                                   |
| --------------------------------------------- | ---------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | `merge_clean` flag                                                                       |
| `src/aigen_join.c`                            | `merge_clean` nonzero build-key admission                                                |
| `src/aigen_join_codegen.c`                    | Skip key-zero branch and dead carried zero stores when clean is set                      |
| `src/aigen_join_bench.c`                      | Try clean sorted-merge admission then fall back to plain sorted merge                    |
| `src/aigen_join_grid.c`                       | `sorted_merge_clean_c32_hoist` and parallel clean candidates (parallel remains rejected) |
| `tests/test_join_kernel.c`                    | `AIGEN_GATE_SORTED_MERGE` extended with clean path                                       |
| `feedback/0074-merge-cleanup.md`              | This decision note                                                                       |
| `docs/receipts/join-architecture-2026-12-18/` | `grid-clean-*.json` and auto-plan decisions                                              |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: three cases exact
  (1-partition, 4-partition, clean 1-partition), 1,500 groups each.
- Paired 21-round grids: clean t1 exact/eligible relMAD 0.006/0.001; t4 arms
  show clean slower and auto-plan keeps the old candidate.
- Final eight-scenario suite with clean t1 admission: geometric-mean ratio
  0.134731 (7.42x), eight wins, zero unresolved, `matches_tree: true`, worst
  ratio 0.372739; Q3 single-thread arms measure 27.146 ms SF1 (0.372739) and
  57.888 ms SF2 (0.370710), four-thread 9.716 ms SF1 (0.300496) and 20.325 ms
  SF2 (0.344953), all Q3 top-10 answers checked against DuckDB.
- Full repository gates (`make test`, `make test-lane`, `make test-filc`,
  `make test-asan`, `make test-suite-tools`, `make test-flow-tools`,
  `make check-policy`, `make verify`, `make release-flow`, md-lint,
  public-tree).

## Decision log

| Observation                                                          | Decision                                                                                   |
| -------------------------------------------------------------------- | ------------------------------------------------------------------------------------------ |
| Build scan 1.75 ms, probe predicate/sum ~2.0 ms, merge dominates     | Focus on probe-key cursor and per-group dead work, not predicates or build filtering       |
| Scalar assembly is ~10 instructions/row, 2.02M branch misses         | Try cursor rewrites only if they cut both instructions and mispredicts; all four lost      |
| Clean removes 1.5M key-zero tests and 1.45M dead carried zero stores | Carry clear for t1 after paired wins (-2.28%/-1.93%); keep fallback for zero keys          |
| Clean slightly slower at t4 (+1.45%/+1.30%)                          | Do not promote clean for parallel t4; keep `sorted_merge_parallel4_c32_hoist`              |
| Remaining gap is scalar branch/instruction bound                     | Next single-thread work needs a fundamentally better merge decomposition, not more peeking |
