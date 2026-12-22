---
id: "0080"
title: "Host-native join kernel target: -11.2%/-10.1% t1, -8.3%/-8.8% t4 Q3"
status: done
priority: P1
area: [join, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Compile admitted sorted-merge kernels for the detected host CPU and features so explicit 8-lane vectors use AVX-512/AVX2 mask operations instead of generic SSE2 packing"
compat: "native_target requires sorted_merge; bench tries it in the sorted-merge admission path and falls back to generic target if target detection or validation fails. Existing generic candidates remain as paired baseline arms."
---

# Host-native join kernel target

## Summary

After feedback 0079, perf showed the generic kernel at ~80M instructions and
~56M cycles on Q3 SF1: explicit `<8 x i32>` masks were lowered to SSE2
`pcmpeqd`/`pcmpgtd` plus `packssdw`/`packsswb`/`pmovmskb` sequences of

~15-18 instructions per mask. The flow pipeline already compiles with native
target specialization; this round adds the same explicit target choice to
the join kernel.

`native_target` calls `jitkit_target_host` and passes `host.cpu` and
`host.features` in `jitkit_config`. On the measurement host this selects
`icelake-server` with AVX-512F/BW/VL/DQ.

The same explicit `<8 x i32>` IR then lowers to AVX-512 mask register
operations (`vpcmpeqd`/`vpcmpltd`/`kmovd`) instead of SSE2 pack sequences,
cutting generated instructions without changing the join algorithm or

output order.

Paired 21-round grids (predeclared 1% margin, all exact and eligible):

| Scenario     | baseline ms | native ms | vs baseline | relMAD baseline/native | auto-plan                                                                        |
| ------------ | ----------: | --------: | ----------: | ---------------------: | -------------------------------------------------------------------------------- |
| SF1 t1 cap1M | 20.785      | 18.449    | -11.24%     | 0.0068 / 0.0103        | carry `sorted_merge_buildmaskfast_matchmask_skipmask_native_c32_hoist`           |
| SF2 t1 cap4M | 45.787      | 41.143    | -10.14%     | 0.0014 / 0.0015        | carry `sorted_merge_buildmaskfast_matchmask_skipmask_native_c32_hoist`           |
| SF1 t4 cap2M | 8.884       | 8.150     | -8.26%      | 0.0205 / 0.0243        | carry `sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_c32_hoist` |
| SF2 t4 cap4M | 17.766      | 16.209    | -8.76%      | 0.0034 / 0.0051        | carry `sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_c32_hoist` |

All arms stayed exact and eligible with relMAD <= 0.0243. The generated object
grows from 3760 to 4608 bytes because AVX-512 lowering keeps wider mask/compare
forms and the tail scalar code; compile CPU stays ~47-49 ms.

## Rejected sub-options in this round

- **Compact generic mask lowering** (combined single-i64 match phi, nonzero cttz
  flags, vector zero sum store): a 21-round SF1 t1 grid moved 20.889 -> 20.795 ms,
  only -0.45%, below the 1% margin; reverted instead of keeping unmeasured
  complexity.
- **AVX2-only `x86-64-v3` target**: a pure-kernel diagnostic measured 16.84 ms
  vs 16.62 ms for host-native `icelake-server` at SF1; the host-native target
  stays the default for this host.

## Architecture / Flow

```text
graph: flat
[plan: native_target admitted with sorted_merge]
                         |
[jitkit_target_host -> config.cpu, config.features]
                         |
[explicit <8 x i32> match/skip masks legalized by host target]
                         |
[AVX-512 mask-register compares replace SSE2 pack/movmsk sequences]
                         |
[paired grid: t1 -11.2%/-10.1%, t4 -8.3%/-8.8%]
```

## Code targets

| Target                                        | Change                                                                                    |
| --------------------------------------------- | ----------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | `native_target` plan flag                                                                 |
| `src/aigen_join.c`                            | Require `sorted_merge` when `native_target` is set                                        |
| `src/aigen_join_bench.c`                      | Set `jitkit_config.cpu/features` from `jitkit_target_host` when native target is admitted |
| `src/aigen_join_grid.c`                       | `native_target` grid field and single-thread/parallel4 native candidates                  |
| `tests/test_join_kernel.c`                    | Native target config in the sorted gate and 13 exact cases including parallel4 native     |
| `feedback/0080-native-target.md`              | This decision note                                                                        |
| `docs/receipts/join-architecture-2026-12-18/` | `grid-native-*.json` and `plan-native-*.json`                                             |
| `docs/receipts/tpch-suite-native-2026-12-18/` | Eight suite compare receipts, manifest and suite auto-plan                                |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: thirteen cases exact,
  1,501 groups each, including native single-thread and parallel4 paths.
- Paired 21-round grids at SF1/SF2 t1 and t4: all arms exact/eligible, relMAD
  <= 0.0243, auto-plan carries the native candidates at all four scenarios.
- Final eight-scenario suite (`docs/receipts/tpch-suite-native-2026-12-18`):
  geometric-mean ratio 0.116402 (8.59x), eight wins, zero unresolved,
  `matches_tree: true`, worst ratio 0.281743; Q3 single-thread 19.421 ms SF1
  (0.252509) and 42.277 ms SF2 (0.261661), four-thread 7.586 ms SF1 (0.233992)
  and 16.088 ms SF2 (0.281743), all Q3 top-10 answers checked against DuckDB.
- Full repository gates rerun on the final source digest before merge.

## Decision log

| Observation                                                           | Decision                                                                             |
| --------------------------------------------------------------------- | ------------------------------------------------------------------------------------ |
| Generic `<8 x i32>` masks lower to SSE2 pack/movmsk sequences         | Pass host target cpu/features to jitkit when `native_target` is admitted             |
| Native target wins t1 -11.2%/-10.1% and t4 -8.3%/-8.8%                | Promote native target in sorted-merge admission; keep generic arm as paired baseline |
| Compact generic lowering only -0.45% below the 1% margin              | Revert it; do not ship an unmeasured candidate                                       |
| AVX2-only x86-64-v3 is slightly slower than host AVX-512 on this host | Keep host-native features; portability remains through host detection and exact gate |
