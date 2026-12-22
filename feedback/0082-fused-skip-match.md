---
id: "0082"
title: "Fused skip/match key reuse: -5.6%/-4.5% t1 Q3; t4 keeps wide-skip below the 1% margin"
status: done
priority: P1
area: [join, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Reuse the 16-lane skip block's loaded probe-key vector to derive equality bits for the match run, removing the separate 8-lane key load/compare on 93.6% of Q3 groups"
compat: "fused_skip_match requires sorted_merge, skip_mask, wide_skip and match_mask; bench admits it with the t1 sorted-merge plan and clears it on match_mask fallback. Parallel4 grid candidates keep both wide-skip and fused arms so auto_plan decides per scenario."
---

# Fused skip/match key reuse

## Summary

Before changing code this round, the current `25bbd9f` native + 16-lane
skip kernel was attributed with kernel-only perf counters, perf samples,
ablation variants and dynamic path statistics (SF1, capacity 1M, core 16):

- kernel-only slopes: 45.06M cycles, 51.46M instructions, 8.48M branches,
  214,932 branch misses, 1.63M L1 misses and 81,183 LLC load misses;
- sample shares: skip loop 28.5%, match full block 26.1%, pass aggregation
  32.4%, group init 3.7%, build-mask full block 1.3%; ablation deltas show
  the marginal cost is smaller than sample shares for overlapped regions:
  `no-skip-mask` +15.75%, `no-match-mask` +21.13%, `no-build-mask` +11.48%,
  `probe-reject-all` -16.46%, `probe-all-pass` +55.41%, `build-zero` -98.17%,
  `generic` target +14.36%, `skip8` +5.83%;
- dynamic SF1 paths: 726,663 groups, 2.91M matched probe rows, 3.09M skipped
  rows and 151,291 joined rows; 351,934 groups have zero gap; 16-lane skip
  executes 776,575 blocks (49,914 all-less continuations, 726,661 partial
  exits) while the 8-lane match executes 726,661 full blocks with no
  all-equal continuation (runs 1..7 uniformly); 46,875 build blocks have no
  zero/full mask and average 15.5 passing bits.

The skip block already loads 16 contiguous probe keys and compares them with
the build key.

Q3 has 726,663 groups and every group runs both a 16-lane skip block (64 B)
and an 8-lane match equality load (32 B): 49.7 MB + 23.3 MB of key load
requests for a 24 MB probe-key column.

`fused_skip_match` reuses the same 16-lane loaded vector to compute equality
bits, derives the match run inside the block and falls back to the existing
8-lane match loop whenever the run reaches the 8-lane or block

boundary. In SF1, 679,973 groups (93.6%) take the fused fast path and 46,690
(6.4%) take the fallback.

A second candidate, `prefetch_pass`, was tested and rejected in the same
round: it pipelined pass aggregation one match block behind and prefetched
the probe aggregate columns for the current pass rows.

It cut LLC load misses from 81,183 to 6,009 (-92.6%) and stayed exact, but
cycles moved 45.06M -> 45.28M (+0.50%) while instructions grew 51.46M ->
63.78M (+24%) from pipeline state and register pressure.

The prefetch experiment proves LLC miss latency was overlapped and not on
the critical path; the candidate was reverted.

Fused skip/match kernel-only slopes on SF1: cycles 45.06M -> 42.06M
(-6.65%), instructions 51.46M -> 57.38M (+11.5%), branches 8.48M -> 5.86M
(-31%), branch misses 214,932 -> 260,842, while L1 and LLC misses stayed

flat. The extra ALU work is cheaper than the removed key load dependency and
branches.

Paired 21-round grids (predeclared 1% margin, all arms exact and eligible):

| Scenario     | wide-skip ms | fused ms | vs baseline | relMAD wide/fused | auto-plan                                                                                                         |
| ------------ | -----------: | -------: | ----------: | ----------------: | ----------------------------------------------------------------------------------------------------------------- |
| SF1 t1 cap1M | 17.549       | 16.562   | -5.62%      | 0.0095 / 0.0104   | carry `sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_fused_c32_hoist`                             |
| SF2 t1 cap4M | 39.140       | 37.389   | -4.47%      | 0.0022 / 0.0040   | carry `sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_fused_c32_hoist`                             |
| SF1 t4 cap2M | 7.966        | 7.896    | -0.88%      | 0.0043 / 0.0218   | unresolved (0.88% < 1%); keep `sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist` |
| SF2 t4 cap4M | 15.863       | 15.775   | -0.56%      | 0.0043 / 0.0037   | unresolved (0.56% < 1%); keep `sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist` |

The refreshed eight-scenario suite
(`docs/receipts/tpch-suite-fused-2026-12-18`, source digest
`5f7cb21ccf8c7c9d7a4c68e9df4fcb0b1fb7eae72aa16ce32a4b5ee90d0dc461`) reaches

geomean 0.115833 (8.63x), eight wins, zero unresolved, `matches_tree: true`,
worst 0.272543.

Q3 single-thread is 17.258 ms SF1 and 40.806 ms SF2; Q3 four-thread keeps
the wide-skip arm at 7.991 ms SF1 and 16.013 ms SF2.

The suite's Q3 SF2 single-thread sample was noisier than its paired grid;
the paired grids remain the decision evidence. The claim remains
`bounded-specialized-suite` and `general_sota=false`.

## Architecture / Flow

```text
graph: flat
[16-lane skip block loads probe keys once]
                         |
[lt mask -> ctz(~lt) gap advance; eq mask from the same vector]
                         |
[run ends inside known lanes and 8 rows available?]
              | yes                         | no (6.4% SF1)
[8-lane predicate mask; pass bits]    [existing 8-lane match block loop]
                         |                     |
[aggregate into dense group] <--------+ [tail / long-run fallback]
```

## Code targets

| Target                                        | Change                                                                                                |
| --------------------------------------------- | ----------------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | `fused_skip_match` plan flag                                                                          |
| `src/aigen_join.c`                            | Require `sorted_merge`, `skip_mask`, `wide_skip` and `match_mask`                                     |
| `src/aigen_join_codegen.c`                    | Predicate-only block helper; skip helper returns equality bits; fused fast path with fallback and PHI |
| `src/aigen_join_grid.c`                       | Grid field and single/parallel4 fused candidates (59 entries)                                         |
| `src/aigen_join_bench.c`                      | Enable fused flag in t1 sorted-merge admission; clear it with `match_mask` fallback                   |
| `tests/test_join_kernel.c`                    | Sorted gate extended to 17 exact cases including fused single/parallel4                               |
| `docs/receipts/join-architecture-2026-12-18/` | `grid-fused-*.json`, `plan-fused-*.json`                                                              |
| `docs/receipts/join-attribution-2026-12-18/`  | Perf ablation, sample-region and candidate counter receipts                                           |
| `docs/receipts/tpch-suite-fused-2026-12-18/`  | Eight suite compare receipts, manifest and suite auto-plan                                            |
| `feedback/0082-fused-skip-match.md`           | This decision note                                                                                    |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: seventeen cases exact,
  1,501 groups each, including fused single/parallel4 plus existing long
  match-run and skip-gap fallback cases.
- Paired 21-round grids: all exact/eligible; t1 auto_plan carries fused, t4
  remains unresolved below the predeclared 1% margin and keeps wide-skip.
- Final suite: geomean 0.115833 (8.63x), eight wins, zero unresolved,
  `matches_tree: true`, worst 0.272543; Q3 top-10 answers checked against
  DuckDB for all four Q3 scenarios.
- Full repository gates rerun on the final source digest before merge.

## Decision log

| Observation                                                           | Decision                                                                            |
| --------------------------------------------------------------------- | ----------------------------------------------------------------------------------- |
| SF1 samples: skip 28.5%, match 26.1%, pass 32.4%, build mask 1.3%     | Target skip/match key load reuse; do not prioritize build-mask instruction cleanup  |
| Ablations: no-build-mask +11.5% cycles despite 1.3% sample share      | Keep build mask; sample share alone understates its branch-miss elimination value   |
| Prefetch pass: LLC misses -92.6% but cycles +0.50%, instructions +24% | Reject and revert; LLC miss latency is overlapped                                   |
| Fused key reuse wins t1 -5.62%/-4.47% and auto_plan carries it        | Promote fused skip/match in t1 admission; keep 8-lane match and wide-skip fallbacks |
| t4 fused leads -0.88%/-0.56% are below the predeclared 1% margin      | Keep parallel4 wide-skip arm; do not hand-promote a below-margin t4 result          |
| Suite geomean 0.115833 vs 0.116541, Q3 SF2 t1 noisy in suite          | Report paired grids as decision evidence and suite as bounded snapshot              |
