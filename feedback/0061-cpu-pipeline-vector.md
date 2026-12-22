---
id: "0061"
title: "CPU pipeline: dynamic vector implementation from admitted widths and present groups"
status: done
priority: P1
area: [perf, codegen, tools, jitkit]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Cut vector port pressure by generating a data-dependent implementation instead of one fixed vector loop"
compat: "Flow plans, result semantics and the direct/masked/packed strategies are unchanged; vector gains ablation candidates."
---

# CPU pipeline vector implementation

## Summary

The flow vector loop was port-bound on Q1: user-region counters for SF1
showed `uops_dispatched.port_0` 16.2M and `port_5` 18.9M against 19.1M
cycles, while `port_1` was nearly idle.

The loop spent 24 masked vector adds per 8 rows (4 present groups × 6 sums),
mostly for sums whose admitted whole-input bound fits in 32 bits.

The generator now chooses the vector implementation from the admitted plan
and data bounds instead of using one fixed loop:

- pair two 32-bit-safe sums into one 64-bit accumulator when the whole-input
  bound fits `UINT32_MAX`; Q1 packs `count` (constant high half) with
  `quantity` using one `vporq`, reducing 24 masked adds to 20 per 8 rows;
- multiply in 32-bit lanes when the admitted product bound fits `UINT32_MAX`;
  Q1 computes `price * (100 - discount)` narrow and widens once;
- keep the existing `freeze` passthru masked add, now through jitkit's
  `jitkit_ir_masked_add` so the pattern lives in the shared lane.

Twenty-one paired rounds on the physical host: Q1 `vector` fell from 6.705
ms to 6.292 ms at SF1 (-6.16%) and from 13.447 ms to 12.586 ms at SF2
(-6.40%) against `vector_base`.

Q6 stayed in its memory-bound noise band (about 2.39-2.50 ms SF1, 5.53-5.58
ms SF2, no resolved difference).

The official flow grid with `direct,masked,packed,vector` still selects
`vector` at all four scenarios; final DuckDB 2.0.1 paired ratios are
0.025699/0.025758 for Q1 and 0.114571/0.122154 for Q6, all eligible.

## Architecture / Flow

```text
graph: flat
[admitted plan + measured data ranges] -> [dynamic vector implementation]
                                  |
       [pack two 32-bit-safe sums] + [32-bit multiply when bound fits]
                                  |
                  [freeze passthru merge-masked add]
                                  |
      [paired ablation + official grid -> auto-plan -> DuckDB 2.0.1]
```

The generator computes node upper bounds from the already-admitted ranges.

If at least two sums in a chunk satisfy `max_per_row * rows <= UINT32_MAX`,
it packs the pair (preferring a constant high half so the atom is one OR)
and unpacks the reduced scalar into two exact slots.

If a multiply node's range fits `UINT32_MAX`, it truncates operands to
32-bit vector lanes, multiplies, and widens the exact product; otherwise it
keeps 64-bit multiply.

Present-group scanning remains the source of the mask count. No branch is
query-name specific: Q1 and Q6 use the same rules on different admitted
bounds and groups.

Batching remains 2048 rows.

A separate paired probe changed the batch to 4096: Q1 improved about
1.2-1.3%, but Q6 SF1 did not improve and the change would couple a harness
constant to plan features; it is left out of this single variable commit

rather than silently mixed in.

Q6 is memory-bound (about 1.0-1.3 cycles/row with 25-27% first-touch line
misses); manual unroll four vectors gave no resolved gain over the
compiler's two-vector unroll, and byte-lane group masks were slower because

they did not reduce the dominant masked-add count.

## Code targets

| Boundary            | Files                                                                                                       |
| ------------------- | ----------------------------------------------------------------------------------------------------------- |
| strategy and IR     | `include/aigen_flow.h`, `src/aigen_flow_codegen.c`                                                          |
| measurement CLI     | `src/aigen_flow_bench.c`, `scripts/flow_protocol.py`, `scripts/bench_flow.py`, `scripts/compare_flow.py`    |
| shared lane pattern | `../jitkit/include/jitkit_ir.h`, `../jitkit/src/jitkit.c`, `../jitkit/feedback/0006-pipeline-ir-helpers.md` |
| regressions         | `tests/test_flow_kernel.c`                                                                                  |
| receipts            | `docs/receipts/flow-cpu-2026-12-18/`                                                                        |

## Verification gates

All 9 implementations (direct, masked, packed, vector, vector_base,
vector_pack, vector_mask8, vector_unroll, vector_mul32) pass Q1/Q6 lengths
0..4097, custom DAG and 270 randomized generic/native lanes against the C

oracle. The existing LLVM stride/lane/mask mutation replays still fail the
mutated lane.

The group-pipeline formal model is re-run and archived under
`docs/receipts/formal-flow-cpu-*`: good and rerun pass with 217 generated
and 81 distinct states, while each named mutation violates its intended

invariant. Final official grids and comparisons are quiet-host and stability
eligible; the unquiet Q6 SF2 grid and Q1 SF2 ablation grid are retained but
not used for decisions.

`make test`, `make test-filc`, `make test-asan`, `make test-lane`,
`make test-flow-tools`, `make check-policy`, `make lint-docs`, code-lint and
`scripts/check-public-tree.py` are required before commit.

## Decision log

| Observation                                                  | Decision                                                                      |
| ------------------------------------------------------------ | ----------------------------------------------------------------------------- |
| Q1 port 0/5 saturate; 24 masked adds per 8 rows              | Pack admitted 32-bit-safe sum pairs and narrow multiply; measure each feature |
| `vector_pack` alone is -5.6%, `vector_mul32` alone is -1.5%  | Keep dynamic `vector` with both; explicit variants remain ablation candidates |
| `vector_mask8` is +1.5% slower on Q1                         | Rejected; byte-lane compares do not reduce the masked-add bottleneck          |
| `vector_unroll` is unresolved/slower on Q6 memory-bound loop | Rejected for this commit; preserve as an explicit candidate                   |
| Q6 is memory-bound and unaffected within noise               | Do not claim a Q6 speedup; keep Q6 default vector behavior                    |
| Freeze passthru now used by both generator and shared lane   | Move the pattern to jitkit and call it from ai-gen                            |
| Batch 4096 helps Q1 ~1.3% but not Q6                         | Leave out of this one-variable change and record the probe                    |
