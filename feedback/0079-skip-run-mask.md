---
id: "0079"
title: "8-lane vector skip-run mask for sorted merge: -3.5%/-3.7% t1, -1.0%/-1.5% t4 Q3"
status: done
priority: P1
area: [join, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Replace scalar skip-loop comparisons and variable loop exits with an explicit 8-lane vector less-than mask and ctz-based advance"
compat: "skip_mask requires sorted_merge; bench tries it during sorted-merge admission. Non-clean and plain sorted-merge fallbacks remain available, and match_mask's i32 predicate restriction stays independent."
---

# Skip-run mask compaction

## Summary

Feedback 0078 removed the match-loop exit branch and left ~1.7M branch
misses per kernel partly in the scalar skip path: Q3 SF1 has 726,663 groups,
3.09M skipped probe rows, 351,934 groups with zero skip gap, and

374,729 groups with a nonzero gap averaging 8.25 rows. This round adds
`skip_mask`:

- full 8-row skip blocks load `<8 x i32>` probe keys and compare signed `<`
  against the build key, producing an 8-bit mask via `<8 x i1>` to i8 bitcast;
- `advance = cttz(~mask)` is the number of leading rows less than the build key
  (0..8); a `0xFF` mask advances 8 and continues, a partial mask exits directly;
- a compact scalar tail handles the final fewer-than-8 rows without overread;
- validation requires only `sorted_merge`; bench enables `skip_mask` with the
  clean/build-mask/match-mask admission path.

Paired 21-round grids (predeclared 1% margin, all exact and eligible):

| Scenario     | baseline ms | skip-mask ms | vs baseline | relMAD baseline/fast | auto-plan                                                                 |
| ------------ | ----------: | -----------: | ----------: | -------------------: | ------------------------------------------------------------------------- |
| SF1 t1 cap1M | 21.382      | 20.634       | -3.50%      | 0.0085 / 0.0088      | carry `sorted_merge_buildmaskfast_matchmask_skipmask_c32_hoist`           |
| SF2 t1 cap4M | 47.333      | 45.599       | -3.66%      | 0.0017 / 0.0014      | carry `sorted_merge_buildmaskfast_matchmask_skipmask_c32_hoist`           |
| SF1 t4 cap2M | 8.933       | 8.842        | -1.01%      | 0.0208 / 0.0114      | carry `sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_c32_hoist` |
| SF2 t4 cap4M | 18.019      | 17.754       | -1.47%      | 0.0061 / 0.0043      | carry `sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_c32_hoist` |

The generated kernel object grows from 3680 to 3760 bytes at single-thread
because of the vector skip plus scalar tail. All arms stayed exact and
eligible with relMAD <= 0.0208.

The t4 lead is close to the 1% floor at SF1 (-1.01%), so that arm is
retained only because the paired 21-round auto-plan decision clears the
predeclared margin without any threshold change.

## Architecture / Flow

```text
graph: flat
[build key loaded; p from previous group]
                         |
[p < probe_high? no -> skip_exit]
                         |
[remaining >= 8? no -> scalar tail loop]
                         |
[8 lanes: vector probe-key < build-key mask]
                         |
[advance = ctz(~mask); p += advance]
                         |
[mask == 0xFF? continue next 8 lanes; else skip_exit -> init group]
```

## Code targets

| Target                                           | Change                                                                                            |
| ------------------------------------------------ | ------------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                           | `skip_mask` plan flag                                                                             |
| `src/aigen_join.c`                               | Require `sorted_merge` when `skip_mask` is set                                                    |
| `src/aigen_join_codegen.c`                       | `emit_skip_block_mask`, 8-lane skip loop, `0xFF` continuation and scalar tail                     |
| `src/aigen_join_bench.c`                         | Enable `skip_mask` in the sorted-merge admission attempt; keep fallbacks                          |
| `src/aigen_join_grid.c`                          | `skip_mask` grid field and single-thread/parallel4 skip-mask candidates                           |
| `tests/test_join_kernel.c`                       | Gate extended to 11 exact sorted-merge cases; synthetic dataset covers zero-gap and long-gap skip |
| `feedback/0079-skip-run-mask.md`                 | This decision note                                                                                |
| `docs/receipts/join-architecture-2026-12-18/`    | `grid-skipmask-*.json` and `plan-skipmask-*.json`                                                 |
| `docs/receipts/tpch-suite-skip-mask-2026-12-18/` | Eight suite compare receipts, manifest and suite auto-plan                                        |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: eleven cases exact,
  1,501 groups each, including 12-row match runs and long/zero skip gaps.
- Paired 21-round grids at SF1/SF2 t1 and t4: all arms exact/eligible, relMAD
  <= 0.0208, auto-plan carries the skip-mask candidates at all four scenarios.
- Final eight-scenario suite (`docs/receipts/tpch-suite-skip-mask-2026-12-18`):
  geometric-mean ratio 0.123361 (8.11x), eight wins, zero unresolved,
  `matches_tree: true`, worst ratio 0.302596; Q3 single-thread 21.443 ms SF1
  (0.302596) and 46.479 ms SF2 (0.297891), four-thread 8.412 ms SF1 (0.256828)
  and 17.467 ms SF2 (0.297282), all Q3 top-10 answers checked against DuckDB.
- Full repository gates rerun on the final source digest before merge.

## Decision log

| Observation                                                             | Decision                                                                    |
| ----------------------------------------------------------------------- | --------------------------------------------------------------------------- |
| 3.09M skipped rows and variable skip-loop exits remain after match mask | Replace scalar skip loop with explicit 8-lane vector less-than mask         |
| Skip mask smoke wins -4.1% and 21-round grids win -3.5%/-3.7% at t1     | Promote `skip_mask` in sorted-merge admission; keep grid arms and fallbacks |
| t4 SF1 lead is only -1.01% but exceeds the predeclared 1% margin        | Retain with explicit note; do not alter margin or relMAD gates              |
| Q1/Q6 suite ratios move with host noise while Q3 improves ~5% to 7%     | Report suite geomean with paired grid as the decision evidence for Q3       |
