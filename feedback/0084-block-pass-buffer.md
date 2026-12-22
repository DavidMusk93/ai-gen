---
id: "0084"
title: "Block-buffered pass aggregation with prefetch: -6.6%/-6.1% t1, -5.2%/-5.2% t4 Q3"
status: done
priority: P1
area: [join, codegen, perf, measurement]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Turn the sparse pass loop into a block-local buffered stage so pass rows are prefetched well before aggregation, without carrying pipeline state across every group"
compat: "block_pass_buffer requires fused_skip_match, build_mask and build_mask_fast; bench enables it with the ordered plan and clears it on fused/build-mask fallback. Fallback groups keep immediate aggregation; grid keeps wide/fused/vec baselines."
---

# Block-buffered pass aggregation

## Summary

The 0083 model left two structural costs: the fused pass loop had 9.14M
cycles marginal cost and 65.9% of LLC load misses on sparse price/discount
columns, while a one-group software pipeline (`prefetch_pass`) failed

because carrying pending state through every group added register pressure
and 24% instructions. The new design amortizes the defer over the 32-row
build block that the mask loop already visits.

At block start the pass-record count is reset.

When a fused fast-path group has a nonzero `pass_mask`, it records
`(out, probe p, pass_mask)` into three fixed 32-entry stack arrays and
issues prefetches for the aggregate probe columns at rows p and p+7.

Scanning the remaining groups of the block gives the prefetch hundreds of
cycles of lead time at negligible register pressure.

When the current build mask exhausts (`mask_advance`), the buffered entries
are aggregated in recording order before advancing to the next 32-row block.

Fallback groups keep the immediate pass loop; per-group bit order and FP
addition order are unchanged.

SF1 dynamic basis: 46,875 full build blocks, 726,663 groups and 57,228
groups with pass rows, only 1.22 pass groups per full block on average; the
32-entry buffer cannot overflow because a 32-row block has at most 32

groups and each fast-path group records at most once. Fallback and tail
paths remain immediate or bounded by the same block.

Perf slopes vs fused+vec (SF1, capacity 1M, core 16): cycles 41.27M ->
38.80M (-5.99%), instructions 54.58M -> 56.56M (+3.64%), branches 5.86M ->
6.62M, branch misses 263.5k -> 292.3k, LLC load misses 81,463 -> 13,667

(-83.2%). Alternating A/B median moved 14.8085 -> 13.7908 ms (-6.87%);
object bytes 4040 -> 4200 and compile CPU ~39.3 -> ~42.5 ms.

Paired 21-round grids (1% margin, all arms exact/eligible) resolve all four
plans and carry fused+vec+blockpass:

| Scenario     | vec ms | blockpass ms | vs vec | lead over next | relMAD vec/block | carried             |
| ------------ | -----: | -----------: | -----: | -------------: | ---------------: | ------------------- |
| SF1 t1 cap1M | 16.374 | 15.297       | -6.58% | 7.04%          | 0.0019 / 0.0122  | single blockpass    |
| SF2 t1 cap4M | 37.212 | 34.942       | -6.10% | 6.50%          | 0.0050 / 0.0058  | single blockpass    |
| SF1 t4 cap2M | 7.713  | 7.311        | -5.21% | 5.49%          | 0.0085 / 0.0270  | parallel4 blockpass |
| SF2 t4 cap4M | 15.669 | 14.850       | -5.23% | 5.51%          | 0.0103 / 0.0074  | parallel4 blockpass |

The refreshed suite (`docs/receipts/tpch-suite-blockpass-2026-12-18`, source
digest `0665d8dec0c7505762a1f9e165a65e0cd375931df73d8552c8070551d1df3a2c`)
reaches geomean 0.112282 (8.91x), eight wins, zero unresolved,

`matches_tree: true`, worst 0.258189. Q3 suite times are 16.027 ms SF1 and
35.591 ms SF2 at t1, and 7.480 ms SF1 and 14.937 ms SF2 at t4. Claim remains
`bounded-specialized-suite` and `general_sota=false`.

## Architecture / Flow

```text
graph: flat
[32-row build block start: reset pass record count]
                         |
[for each passing build group: skip16 -> fused predicate/pass mask]
                         |
[fast path with pass bits: record out,p,mask in 32-entry stack buffer; prefetch price/discount p..p+7]
                         |
[remaining groups in block execute while prefetches resolve]
                         |
[mask exhausted: for each buffered entry, ctz pass bits ascending -> aggregate rows -> store dense group]
                         |
[next 32-row build block]
```

## Code targets

| Target                                           | Change                                                                                              |
| ------------------------------------------------ | --------------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                           | `block_pass_buffer` plan flag                                                                       |
| `src/aigen_join.c`                               | Require `fused_skip_match`, `build_mask`, `build_mask_fast`                                         |
| `src/aigen_join_codegen.c`                       | 32-entry stack buffers, fast-path record + column prefetch, block-end flush loop, block-start reset |
| `src/aigen_join_bench.c`                         | Enable on ordered admission; clear with fused/build-mask fallback                                   |
| `src/aigen_join_grid.c`                          | Grid field and single/parallel4 blockpass candidates (63 entries)                                   |
| `tests/test_join_kernel.c`                       | Sorted gate extended to 21 exact cases including blockpass single/parallel4                         |
| `docs/receipts/join-architecture-2026-12-18/`    | `grid-blockpass-*.json`, `plan-blockpass-*.json`                                                    |
| `docs/receipts/join-attribution-2026-12-18/`     | `block-pass-buffer-sf1.json`                                                                        |
| `docs/receipts/tpch-suite-blockpass-2026-12-18/` | Refreshed suite receipts, manifest, auto-plan                                                       |
| `feedback/0084-block-pass-buffer.md`             | This note                                                                                           |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: 21 exact cases,
  1,501 groups each, including blockpass single/parallel4 and tail blocks.
- Paired 21-round grids: all four plans resolved and carrying blockpass; leads
  7.04%/6.50%/5.49%/5.51%; all exact/eligible.
- Final suite: geomean 0.112282 (8.91x), eight wins, zero unresolved,
  `matches_tree: true`, worst 0.258189; Q3 top-10 answers checked against
  DuckDB for all four Q3 scenarios.
- Full repository gates rerun on final source digest before merge.

## Decision log

| Observation                                                                             | Decision                                                                                      |
| --------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------- |
| Pass loop 9.14M cycles marginal, 65.9% LLC misses, one-group pipeline failed due spills | Amortize defer over existing 32-row build block instead of per-group state                    |
| Only 1.22 pass groups per full block; at most 32 entries per block                      | Use fixed 32-entry stack buffers; block-end flush preserves exact per-group order             |
| LLC misses 81.5k -> 13.7k, cycles -5.99%, A/B -6.87%, grid wins -5.2% to -6.6%          | Promote block_pass_buffer for single and parallel4; keep fallback immediate                   |
| Prefetch hold time comes from scanning remaining groups in the block                    | No per-group pipeline registers; fallback groups stay untouched                               |
| Next structural lever after block buffering                                             | Probe-key block reuse / vector_probe; revisit with a fresh attribution on fused+vec+blockpass |
