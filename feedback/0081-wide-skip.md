---
id: "0081"
title: "16-lane skip-run masks on native target: -5.2%/-4.3% t1, -1.6%/-2.2% t4 Q3"
status: done
priority: P1
area: [join, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Compare 16 probe keys per full skip block on the native target, halving skip blocks and loop branches for Q3's average 8.25-row non-zero gaps"
compat: "wide_skip requires skip_mask; bench enables it with native_target in the sorted-merge admission path. Existing 8-lane generic and native arms remain as paired baselines."
---

# 16-lane skip-run masks

## Summary

Feedback 0080 made the join kernel host-native, turning 8-lane masks into
AVX-512 mask-register compares.

Q3 SF1 still has 3.09M skipped probe rows with 374,729 nonzero-gap groups
averaging 8.25 rows; 147,570 groups have gaps of at least 8 and average
~14.4 rows.

A 16-lane `<16 x i32>` full skip block fits one ZMM compare and a 16-bit
mask, cutting full skip blocks by roughly half and reducing continuation
branches.

Paired 21-round grids (predeclared 1% margin, all exact and eligible):

| Scenario     | baseline ms | wide ms | vs baseline | relMAD baseline/wide | auto-plan                                                                                 |
| ------------ | ----------: | ------: | ----------: | -------------------: | ----------------------------------------------------------------------------------------- |
| SF1 t1 cap1M | 18.500      | 17.542  | -5.18%      | 0.0113 / 0.0088      | carry `sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist`           |
| SF2 t1 cap4M | 41.536      | 39.752  | -4.30%      | 0.0024 / 0.0026      | carry `sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist`           |
| SF1 t4 cap2M | 8.040       | 7.912   | -1.60%      | 0.0207 / 0.0143      | carry `sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist` |
| SF2 t4 cap4M | 16.164      | 15.803  | -2.23%      | 0.0026 / 0.0052      | carry `sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist` |

All arms stayed exact and eligible with relMAD <= 0.0207. The generated
object stays 4608 bytes and compile CPU stays ~48 ms.

Compact single-i64 match-mask lowering was measured in the same iteration on
native (both 64-bit and 32-bit combined masks) and regressed ~4% in smoke;
it was reverted rather than kept.

The refreshed eight-scenario suite
(`docs/receipts/tpch-suite-wide-2026-12-18`, source digest
`c860bfa647f78b6be34aab15a1118505a186fce4c5039a0d462d68e555b9bf4a`) reaches

geomean 0.116541 (8.58x), eight wins, zero unresolved, `matches_tree: true`,
worst 0.274104.

Compared with feedback 0080's suite 0.116402 (8.59x), the suite geomean is
flat/slightly higher because Q1/Q6 and t4 DuckDB times moved with host noise
while Q3 t1 fell ~6%; the paired grids are the decision evidence.

## Architecture / Flow

```text
graph: flat
[plan: skip_mask + native_target + wide_skip]
                         |
[16 probe keys: vector probe_key < build_key -> 16-bit mask]
                         |
[advance = ctz(~mask); mask == 0xFFFF continues next 16 lanes]
                         |
[partial mask exits; fewer than 16 rows use bounded scalar tail]
```

## Code targets

| Target                                        | Change                                                                                                  |
| --------------------------------------------- | ------------------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | `wide_skip` plan flag                                                                                   |
| `src/aigen_join.c`                            | `wide_skip` requires `skip_mask`                                                                        |
| `src/aigen_join_codegen.c`                    | `emit_skip_block_mask` takes lane count/16-bit mask; skip loop full threshold and `0xFFFF` continuation |
| `src/aigen_join_bench.c`                      | Enable `wide_skip` in the sorted-merge admission attempt                                                |
| `src/aigen_join_grid.c`                       | `wide_skip` grid field and single/parallel4 wide-skip candidates                                        |
| `tests/test_join_kernel.c`                    | Gate extended to 15 exact cases including wide-skip single/parallel4                                    |
| `docs/receipts/join-architecture-2026-12-18/` | `grid-wide-*.json` and `plan-wide-*.json`                                                               |
| `docs/receipts/tpch-suite-wide-2026-12-18/`   | Suite compare receipts, manifest and suite auto-plan                                                    |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: fifteen cases exact,
  1,501 groups each, including native and wide-skip single/parallel4.
- Paired 21-round grids: all exact/eligible, relMAD <= 0.0207, auto-plan carries
  wide-skip at all four scenarios.
- Final suite: geomean 0.116541 (8.58x), eight wins, zero unresolved,
  `matches_tree: true`, worst 0.274104; Q3 top-10 checked against DuckDB.
- Full repository gates rerun on the final source digest before merge.

## Decision log

| Observation                                                       | Decision                                                                  |
| ----------------------------------------------------------------- | ------------------------------------------------------------------------- |
| Nonzero skip gaps average 8.25 rows; 147k groups have gap >= 8    | Compare 16 lanes per skip block under a `wide_skip` flag                  |
| Paired grids win t1 -5.2%/-4.3%, t4 -1.6%/-2.2%                   | Promote `wide_skip` in sorted-merge admission; keep 8-lane arms           |
| Compact combined match-mask lowerings regress ~4% on native smoke | Reject and revert; keep pair phis that LLVM lowers efficiently on AVX-512 |
| Suite geomean flat/slightly higher due non-Q3 and t4 noise        | Report paired grids as decision evidence and suite numbers honestly       |
