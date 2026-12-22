---
id: "0058"
title: "Cache-tiled vector row lanes: Q1 and Q6 physical gains"
status: done
priority: P1
area: [plan, codegen, perf, tools, formal]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Utilize cache tiling, register accumulators and masked vector pipeline"
compat: "direct, masked and packed remain available and independently measured"
---

# Cache-tiled vector row lanes: Q1 and Q6 physical gains

## Summary

Q1 packed still executes about34 instructions per scalar row and spends most
cycles on vector packing and memory accumulator read-modify-writes.

The new `vector` strategy treats each2048-row scheduler batch as an L1 cache
tile and processes eight rows per AVX512 vector.

Group×sum accumulators live in zmm registers across the tile, grouped into
chunks of sums so live state stays within32 zmm. A scalar remainder loop
handles partial batches.

On the physical Xeon Platinum8336C host, auto-plan carries `vector` for both
Q1 and Q6 at SF1 and SF2; Q6 improves about3.9-4.4x over direct and Q1
about29.9-30.3% over packed.

| Grid median ms | SF1 Q1 | SF2 Q1 | SF1 Q6 | SF2 Q6 |
| -------------- | ------ | ------ | ------ | ------ |
| direct         | 18.388 | 36.516 | 11.072 | 22.129 |
| packed         | 16.652 | 33.030 | 11.832 | 23.650 |
| vector         | 11.612 | 23.163 | 2.512  | 5.744  |

Vector relative MAD is0.00354/0.00217 for Q1 and0.04528/0.01111 for Q6; all
final grids are quiet-host eligible. Auto-plan reports packed43.4%/42.6%
slower than vector on Q1, and direct340.7%/285.2% slower on Q6.

The first SF2 Q6 grid was unquiet and is retained as
`grid-q6-sf2-unquiet.json`; the quiet r2 grid is the final source of the SF2
Q6 decision.

| Complete query comparison | ai-gen ms | DuckDB2.0.1 ms | ratio    |
| ------------------------- | --------- | -------------- | -------- |
| Q1 SF1 vector             | 11.600026 | 246.858461     | 0.046991 |
| Q1 SF2 vector             | 23.224613 | 492.162006     | 0.047189 |
| Q6 SF1 vector             | 2.804022  | 23.710668      | 0.118260 |
| Q6 SF2 vector             | 5.914087  | 46.332039      | 0.127646 |

Q1 exact SUM/COUNT and strict C/IR means pass; maximum external AVG deltas are
6.938894e-18/7.275958e-12. Q6 exact revenue atoms/count remain
1,231,410,782,283/114,160 and 2,460,935,814,185/227,679.

| Observed energy, joules | SF1 ai-gen | SF1 DuckDB | SF2 ai-gen | SF2 DuckDB |
| ----------------------- | ---------- | ---------- | ---------- | ---------- |
| Q1 package              | 1.614193   | 33.199988  | 3.205009   | 66.114821  |
| Q1 DRAM                 | 0.196651   | 3.929484   | 0.398702   | 7.739459   |
| Q6 package              | 0.396483   | 3.227470   | 0.851378   | 6.344038   |
| Q6 DRAM                 | 0.050307   | 0.385683   | 0.113557   | 0.765337   |

Q1 package observations are95.14%/95.15% lower and Q6 SF2 package86.58%
lower.

Q6 SF1 energy is ineligible: package/DRAM relative MAD is0.1345/0.1402 on
the short2.8ms window, so its medians are retained observations only.

RAPL includes package background, idle and ai-gen IPC; package and DRAM are
separate domains and are not added.

## Architecture / Flow

```text
graph: flat
[2048-row AIGFLOW1 batch: L1 cache tile] -> [8-row vector load/extend]
                                                   |
                         [vector predicates + group index + DAG atoms]
                                                   |
                     [sum chunk: groups x chunk sums in zmm registers]
                                                   |
                    [freeze passthru select -> merge-masked vpaddq]
                                                   |
                 [horizontal lane reduce once per batch + scalar remainder]
                                                   |
                       [21 pairs -> auto-plan margin1% -> DuckDB pairs]
```

The generator computes only nodes needed by the current sum chunk and vector
loads `<8 x i64>` atoms via `vpmovzx*`.

Accumulators are PHIs initialized to zero each batch; each row updates only
its group's mask and adds selected atoms with one merge-masked
`vpaddq {%k}`.

After the chunk's full-vector loop, each accumulator's eight lanes are
reduced and added to `io.result`; rows beyond the full-vector count are
processed by the existing scalar direct loop.

The critical compiler interaction: jitkit's `default<O3>` InstCombine
rewrites `select(mask, acc+atom, acc)` into `acc + select(mask, atom, 0)`,
which lowers to a masked zeroing move plus `vpaddq`.

Q1 then executed about16.7ms despite only85.9M instructions.

Using `freeze(acc)` as the select passthru blocks that rewrite without
semantic change; the backend emits one merge-masked `vpaddq`, reducing Q1
to58.9M instructions and11.6ms.

Q6 vector uses the same path and is near single-core memory bandwidth limits
for its48MB input.

## Code targets

| Boundary         | Files                                                                 |
| ---------------- | --------------------------------------------------------------------- |
| strategy/API     | `include/aigen_flow.h`, `src/aigen_flow_codegen.c`                    |
| measurement/CLI  | `src/aigen_flow_bench.c`, `scripts/bench_flow.py`                     |
| decision/compare | `scripts/auto_plan.py`, `scripts/compare_flow.py`                     |
| regressions      | `tests/test_flow_kernel.c`                                            |
| finite model     | `docs/models/group-pipeline/GroupPipeline.tla`, `scope.json`, `*.cfg` |

## Verification gates

The design model added a `VectorBatch` action over four-row batches with
two-lane vector state plus scalar remainder rows. Correct design and
implementation runs complete81 distinct states with0 pending states.

`DropVectorTail`, `DropVectorMask` and `MisplaceVectorLane` violate
`VectorPrefix`; the four historical mutants also still fail.

Implementation receipts bind source hashes and map `VectorBatch` to
`aggregate_vector`, `column_vector`, `vector_reduce` and the masked-add
select.

Kernel tests cover Q1, Q6 and a custom DAG with generic/native
direct/masked/packed/vector strategies, production tails2049/4097 and15
random plans over120 real JIT lanes.

The vector mutation replay clears the actual LLVM `vector.active` mask for
the first chunk before `jitkit_add_module` and observes an exact result
mismatch.

Pure C, native lane, Fil-C, ASAN/UBSAN, Zig release-flow, Python tooling,
join policy and existing regression gates pass.

## Decision log

1. Hardware counters showed Q1 packed has only1.7% L1 load misses, negligible
   LLC loads and about160 dTLB misses per run; the bottleneck was instructions
   and vector packing/accumulator RMW, not DRAM bandwidth. This motivated a
   cross-row vector tile rather than THP/cache-footprint changes for query time.
2. A first vector implementation using `select(mask, atom, 0)` plus add emitted
   masked move+add. Flipping to select(mask, add(acc,atom), acc) was still
   rewritten by InstCombine after jitkit's `default<O3>` pass. `freeze` on the
   passthru blocks the rewrite; measured Q1 improved from about16.7ms/85.9M
   instructions to11.6ms/58.9M instructions. An attempted LLVM intrinsic
   declaration was rejected because LLVM14 auto-upgrades that removed intrinsic
   and leaves an unresolved JIT symbol when declared manually.
3. Q1 vector chunking uses three sums per chunk (two passes) to fit18 zmm
   accumulators; Q6 uses one chunk for its two sums. DAG pruning is kept for
   compile simplicity even though O3 already eliminated unused chunk nodes.
4. User-region perf medians for vector are33,488,474/66,930,105 cycles and
   58,879,393/117,713,866 instructions on Q1 (9.811 instructions/row,
   IPC1.758); Q6 is8,091,521/17,049,682 cycles and11,203,117/22,397,228
   instructions (1.867/row, IPC1.385/1.314). llvm-mca indicates Q1 is now
   port5-limited; Q6 is close to single-core memory throughput.
5. Vector compilation costs more than direct/packed: compile CPU about70ms for
   Q1 and18.5ms for Q6, object5904/1896 bytes; startup wall is411/755ms Q1 and
   240/470ms Q6 including load/oracle/warmup. These are excluded from query
   timing and are not an end-to-end startup claim.
6. The Q6 SF1 comparison timing, host quiet and exactness gates pass, but its
   energy stability gate is ineligible for the short window; retain the raw
   observation and do not claim validated energy for that cell. Q6 SF2 energy
   is eligible.

Authoritative files are under `docs/receipts/flow-vector-2026-12-17/`: final
grids, plans and DuckDB comparisons for Q1/Q6 at SF1/SF2, plus the retained
unquiet Q6 SF2 grid/plan.

Nine `docs/receipts/formal-flow-vector-*-2026-12-17/` directories preserve
implementation good/mutation/rerun evidence.

This establishes cache-tiled row-vector specialization for two complete
queries on the physical host.

It does not establish a universal CPU port model, general-schema coverage,
multi-thread ai-gen, or memory-allocator improvements; the measured TLB
counters do not support THP as a query-time lever here.
