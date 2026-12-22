---
id: "0083"
title: "Perf-model limit check and vector build mask: -2.0%/-1.8% t1, -3.9%/-3.2% t4 Q3"
status: done
priority: P1
area: [join, codegen, perf, measurement, model]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Attribute the fused kernel to a cycle model, reject local micro-optimizations that do not move cycles, and vectorize the 32-row build mask on native AVX-512"
compat: "build_mask_vec requires sorted_merge, build_mask and build_mask_fast; bench admits it with the ordered plan and clears it together with build_mask on fallback. Existing fused, wide-skip and generic arms remain as paired baselines."
---

# Perf-model limit check and vector build mask

## Summary

The question for this round was whether the current `c7d137a` fused Q3 kernel
had reached its optimization limit. Perf data and ablations say **not a
hardware or algorithmic limit, but a local micro-optimization plateau**.

At the fused kernel on SF1 (capacity 1M, core 16): 42.06M cycles, 57.38M
instructions, 5.84M branches, 260,842 branch misses, 1.62M L1 load misses
and 82.6k LLC load misses.

Per group that is 57.9 cycles, 79 instructions and IPC 1.36, far below
issue-width saturation.

Sample regions are skip/fastcond 34.5%, fused pass 32.6%, fused predicate
14.4%, group init 3.4%, dispatch 2.6%, build key 2.1%, build mask 1.3% and
fallback 5.6%.

Ablations sharpen the model: removing pass aggregation with a rejecting
probe predicate saves 9.14M cycles (-21.7%), 112k branch misses and 77k LLC
load misses; making all probe predicate rows pass costs +67.8%;

removing build mask costs +19.9% and 668k branch misses.

The pass loop is the largest single marginal cost on sparse 48 MB aggregate
columns; skip/fastcond and predicate load stalls form the other two serial
load paths.

The probe cursor carries a loop dependency through 16-lane key load,
compare, mask move, ctz and pointer add, so a model floor from IPC alone is
not reachable by one local tweak.

At the same time, local perturbations flattened: condition shortcuts, mask
formula changes, predicate-in-skip, next-block prefetch, register
accumulation and vectorized branchless pass aggregation gave only losses or

sub-margin gains, while **vectorizing the 32-row build mask** removed the
scalar auto-vectorized reduction (~68 instructions per 32-row block, ~3.2M
instructions) and delivered the round's clear win.

`build_mask_vec` replaces the bounds-free 32-lane scalar builder with two
16-lane i32 compares plus mask combine for supported i32 build predicates,
falling back to the existing scalar builder for other types.

It reduces generated object size 4,800 -> 4,040 bytes and compile CPU ~52 ->
~39 ms on SF1, and wins every paired grid (all exact/eligible):

| Scenario     | wide ms | fused ms | fused+vec ms | vs fused | lead over next | relMAD fused/vec |
| ------------ | ------: | -------: | -----------: | -------: | -------------: | ---------------: |
| SF1 t1 cap1M | 17.562  | 16.637   | 16.304       | -2.00%   | 2.04%          | 0.0012 / 0.0107  |
| SF2 t1 cap4M | 39.159  | 37.364   | 36.705       | -1.76%   | 1.80%          | 0.0017 / 0.0034  |
| SF1 t4 cap2M | 7.927   | 7.911    | 7.604        | -3.88%   | 4.04%          | 0.0068 / 0.0200  |
| SF2 t4 cap4M | 15.847  | 15.823   | 15.315       | -3.21%   | 3.31%          | 0.0046 / 0.0084  |

Auto-plan resolves all four plans and carries
`sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_fused_vec_c32_hoist`
or its `parallel4` counterpart.

The refreshed eight-scenario suite
(`docs/receipts/tpch-suite-vec-2026-12-18`, source digest
`2ce7fea9d593406323edd584cfdb9581e0d63d461193e3704e18192e1bc34c99`) reaches

geomean 0.113796 (8.79x), eight wins, zero unresolved, `matches_tree: true`,
worst 0.264561. Q3 suite times are 17.087 ms SF1 and 37.545 ms SF2 at t1,
and 7.908 ms SF1 and 15.385 ms SF2 at t4.

The claim remains `bounded-specialized-suite` and `general_sota=false`.

## Rejected local candidates

| Candidate                                                        | Measurement                                                                                                       | Decision                                                              |
| ---------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------- |
| `fused_simple_cond` (advance <= 8 low-byte shortcut)             | instructions 58.75M -> 52.23M (-6.5M), cycles 41.76M -> 42.36M (+1.45%), branch misses +58k from doubled fallback | reject; key-load fallback cost outweighs ALU saving                   |
| `fused_mask_opt` (`0xFF >> max(advance-8,0)`)                    | instructions 58.75M -> 57.28M (-1.47M), cycles +0.56%                                                             | reject; neutral/slower                                                |
| `fused_pred_skip` (16-lane predicate mask in skip block)         | alternating A/B 14.8225 -> 15.0996 ms (+1.87%)                                                                    | reject; doubling predicate load bytes costs more than latency overlap |
| `next_probe_prefetch` (prefetch next 16-row key/predicate block) | alternating A/B 14.9584 -> 14.9510 ms (-0.05%)                                                                    | reject; no measurable gain                                            |
| `register_accum` (register pass accumulator + popcount)          | alternating A/B 14.9705 -> 14.8884 ms (-0.55%); -0.91% incremental over build_mask_vec                            | sub-margin; not promoted in this one-variable round                   |
| `fused_vec_pass` (8-lane vector product, masked sequential adds) | single diagnostic 15.0966 ms vs ~14.68 ms build_mask_vec; exact verified                                          | reject; fixed 8 serial FP adds/extracts cost more than sparse loop    |
| `prefetch_pass` (previous round one-block pipeline)              | LLC misses -92.6% but cycles +0.50%, instructions +24%                                                            | remain rejected                                                       |

## Architecture / Flow

```text
graph: flat
[32-row build block: 17 base]
                         |
[two 16-lane i32 compares -> 16-bit masks -> low | high<<16]
                         |
[one mask body per passing build row: skip16 -> fused pred/pass -> init/dense group]
```

## Code targets

| Target                                        | Change                                                                                    |
| --------------------------------------------- | ----------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                        | `build_mask_vec` plan flag                                                                |
| `src/aigen_join.c`                            | Require `sorted_merge`, `build_mask`, `build_mask_fast`                                   |
| `src/aigen_join_codegen.c`                    | Full-block i32 vector builder (LE/LT/GE/GT/EQ) with scalar fallback for other types/tails |
| `src/aigen_join_bench.c`                      | Enable `build_mask_vec` in ordered admission; clear with build-mask fallback              |
| `src/aigen_join_grid.c`                       | Grid field and single/parallel4 fused+vec candidates (61 entries)                         |
| `tests/test_join_kernel.c`                    | Sorted gate extended to 19 exact cases including fused+vec single/parallel4               |
| `docs/receipts/join-architecture-2026-12-18/` | `grid-bmv-*.json`, `plan-bmv-*.json`                                                      |
| `docs/receipts/join-attribution-2026-12-18/`  | `fused-model-sf1.json`, `round2-candidates-sf1.json`                                      |
| `docs/receipts/tpch-suite-vec-2026-12-18/`    | Refreshed suite receipts, manifest and suite auto-plan                                    |
| `feedback/0083-vector-build-mask.md`          | This decision note                                                                        |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: nineteen cases exact,
  1,501 groups each, including fused+vec single/parallel4.
- Paired 21-round grids: all exact/eligible, four of four plans resolved and
  carrying fused+vec; leads 2.04%/1.80%/4.04%/3.31%.
- Final suite: geomean 0.113796 (8.79x), eight wins, zero unresolved,
  `matches_tree: true`, worst 0.264561; Q3 top-10 answers checked against
  DuckDB for all four Q3 scenarios.
- Full repository gates rerun on the final source digest before merge.

## Decision log

| Observation                                                                      | Decision                                                                                      |
| -------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------- |
| Model: 57.9 cycles/group, 79 instructions, IPC 1.36, three hot regions           | Not a hardware limit; local micro-opts near a plateau                                         |
| Pass loop marginal 9.14M cycles and 65.9% LLC misses                             | Reject prefetch pipeline and branchless vector pass; keep register accumulation as sub-margin |
| Build mask full block ~68 instructions with auto-vectorized reduction            | Vectorize to two 16-lane i32 compares; fallback for other types                               |
| Vector build mask wins -2.0%/-1.8% t1 and -3.9%/-3.2% t4                         | Promote build_mask_vec; carry fused+vec on all four grids                                     |
| Further large gains need probe-key block reuse or pass-load latency architecture | Next round: structural/new-pit comparison rather than more local condition tweaks             |
