---
id: "0062"
title: "CPU pipeline: batch-lane multi-pair packing and split-half reduction"
status: done
priority: P1
area: [perf, codegen, tests]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Pack every 32-bit-safe sum pair derived from admitted per-batch bounds and cut Q1 masked adds from 20 to 16 per 8 rows"
compat: "The dynamic vector strategy gains the packing rule; vector_singlepack keeps the previous single-pair dynamic implementation as an explicit ablation."
---

# CPU pipeline multi-pair packing

## Summary

The previous dynamic vector implementation packed only one sum pair using
the whole-input bound.

After the first CPU pipeline round it still spent 20 masked adds per 8 rows
on Q1 (4 present groups × 5 atoms), and the Q1 counter still showed the
vector ports as the limiting resource.

The admitted input bounds and the scheduler contract allow a stronger rule:

- each lane accumulates at most `ceil(min(rows, AIGEN_FLOW_BATCH) / 8)` rows
  per batch; for 2048 rows that is 256 rows per lane;
- a sum's per-lane bound `max_per_row * 256` fits in `UINT32_MAX` for Q1
  `quantity`, `base price`, `discount` and `count`, while `discounted price`
  and `charge` stay in 64-bit lanes;
- pair all fitting sums greedily, preferring a constant high half, so Q1 packs
  `count` with `quantity` and `base price` with `discount`;
- because the low 32-bit half of a packed lane can exceed `UINT32_MAX` once
  the eight lanes are summed, horizontally reduce the low and high halves
  separately instead of adding full packed qwords and masking afterward.

Twenty-one paired rounds on the physical host: Q1 dynamic `vector` fell from
6.263 ms to 5.745 ms at SF1 (-8.27%) and from 12.614 ms to 11.569 ms at SF2
(-8.29%) against `vector_singlepack`.

The first Q1 SF2 ablation visit was unquiet and is retained as
`ablation-q1-sf2-unquiet`; the quiet rerun decides.

Q6 emits the same object hash for both strategies (`7d101d61f096ee40`) and
stays inside its memory-bound noise band.

The official `direct,masked,packed,vector` grid selects `vector` at all four
scenarios; final DuckDB 2.0.1 paired ratios are 0.023482/0.023568 for Q1 and
0.117017/0.123446 for Q6, all quiet and stability eligible.

## Architecture / Flow

```text
graph: flat
[admitted plan + data ranges + AIGEN_FLOW_BATCH]
                                  |
     [per-lane max rows = ceil(min(rows, 2048) / 8) = 256]
                                  |
   [greedy pairs of sums whose max_per_row * 256 <= UINT32_MAX]
                                  |
   [freeze passthru merge-masked add per present group and atom]
                                  |
   [split low/high halves before horizontal reduction -> exact 64-bit sums]
                                  |
      [paired ablation -> official grid -> DuckDB 2.0.1 comparison]
```

`vector_sum_fits_u32` accepts the batch-lane bound only for the dynamic
multi-pair path; the older explicit `vector_pack` and `vector_singlepack`
ablations keep their conservative whole-input bound.

`vector_atoms` now packs every fitting pair instead of one pair.

`aggregate_vector` masks and shifts each packed accumulator into two
`<8 x i64>` vectors before `vector_reduce`, so carry from the low half
cannot enter the high half during horizontal reduction; each vector lane

itself was already bounded below 2^32 by the per-lane admission rule. No
branch is query-name specific.

## Code targets

| Boundary        | Files                                                            |
| --------------- | ---------------------------------------------------------------- |
| strategy and IR | `include/aigen_flow.h`, `src/aigen_flow_codegen.c`               |
| measurement CLI | `src/aigen_flow_bench.c`, `scripts/flow_protocol.py`             |
| regressions     | `tests/test_flow_kernel.c` (10 strategies, 300 randomized lanes) |
| receipts        | `docs/receipts/flow-cpu-multipack-2026-12-18/`                   |
| formal evidence | `docs/receipts/formal-flow-multipack-*`                          |

## Verification gates

The role split keeps the existing nine implementations plus the new
`vector_singlepack` ablation: all ten pass Q1/Q6, custom DAG, lengths
0..4097, 270 plus 30 randomized generic/native lanes (300 total), tail

replays and LLVM mask/stride/lane mutation replays.

The group model was re-run for this source: good and rerun pass with 217
generated and 81 distinct states, 0 pending; the eight named mutations
violate their intended invariants.

Final grids, ablations and comparisons are quiet and eligible; Q6 hashes are
identical between the two vector variants.

`make test`, `make test-filc`, `make test-asan`, `make test-lane`,
`make test-flow-tools`, `make check-policy`, `make release-flow`,
`make lint-docs`, code-lint and `scripts/check-public-tree.py` are required

before commit.

## Decision log

| Observation                                           | Decision                                                                         |
| ----------------------------------------------------- | -------------------------------------------------------------------------------- |
| Whole-input bound allowed only one packed pair for Q1 | Use the actual batch-lane bound from `AIGEN_FLOW_BATCH` for the dynamic path     |
| Packed low half overflows during cross-lane reduction | Split low/high halves before horizontal reduction; keep per-lane overflow proof  |
| Q1 vector medians drop 8.27%/8.29% in paired ablation | Fold multi-pair packing into dynamic `vector`; keep `vector_singlepack` ablation |
| Q6 object hash is identical to `vector_singlepack`    | Claim no Q6 change; retain the memory-bound noise record                         |
| A second packed pair adds shift/or work               | Still wins because masked-add count falls from 20 to 16 per 8 rows               |
