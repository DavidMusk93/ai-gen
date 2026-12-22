---
id: "0056"
title: "Packed vector accumulator: branchless mask and physical Q1 gain"
status: done
priority: P1
area: [plan, codegen, perf, tools, formal]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Reduce per-row instructions with explicit packed accumulator lanes"
compat: "direct and masked remain available and independently measured"
---

# Packed vector accumulator: branchless mask and physical Q1 gain

## Summary

Q1's predicate selects98.59% of rows, so filtering is not the bottleneck.
The direct kernel spends most of its budget on per-row instructions and
scalar accumulator updates.

The new `packed` strategy keeps the same row order, predicate, expression
DAG and group radix, but splits each group's eight sum lanes into
power-of-two vector chunks (4+2 for Q1), applies one branchless vector

predicate mask, and performs one load/add/store per chunk. Unused lanes
remain zero.

On the physical Xeon Platinum8336C host, final21-round paired grids carry
`packed` at both scales; auto-plan resolves both decisions at the
predeclared1% margin.

Complete Q1 comparisons against DuckDB2.0.1 pass exact SUM/COUNT and the
predeclared external AVG bound.

| Measurement, median ms | SF1        | SF2        |
| ---------------------- | ---------- | ---------- |
| direct grid            | 18.231841  | 36.358756  |
| packed grid            | 16.410909  | 32.781780  |
| packed time reduction  | 9.99%      | 9.84%      |
| ai-gen vs DuckDB2.0.1  | 16.394304  | 32.776884  |
| DuckDB2.0.1 Q1         | 246.785926 | 493.248470 |
| ai-gen / DuckDB        | 0.066431   | 0.066451   |

Relative to the previous direct baseline, packed reduces instructions per row
from about40 to34.03 and cycles by about10%. Both final grids and both final
comparisons are quiet-host eligible with timing and energy relMAD<=0.10.

| Observed energy, joules | SF1 ai-gen | SF1 DuckDB | SF2 ai-gen | SF2 DuckDB |
| ----------------------- | ---------- | ---------- | ---------- | ---------- |
| selected CPU package    | 2.378351   | 34.491367  | 4.684497   | 68.717903  |
| its DRAM domain         | 0.280449   | 3.920563   | 0.555833   | 7.816969   |

Package observations are93.10%/93.18% lower in these windows. RAPL includes
package background, idle and ai-gen IPC; package and DRAM are separate domains
and are not added. This is not task-exclusive energy.

## Architecture / Flow

```text
graph: flat
[immutable 11-byte/row SoA] -> [actual ranges + overflow admission]
                                             |
                              [predicate + expression DAG]
                                             |
                         [group index + packed 8-lane sums]
                                             |
                       [4-lane chunk + 2-lane chunk, masked]
                                             |
                       [exact sums -> strict post-mean finalization]
                                             |
                     [21 paired visits -> auto-plan margin1%]
                                             |
                  [11 DuckDB pairs -> time + region perf + RAPL]
```

The generator emits vector insert chains and one `splat_bool` mask per
chunk. The mask is built by inserting the scalar predicate into a
`<width x i1>` vector and splatting it with a zero-index shuffle.

Each chunk selects raw atoms against zero, adds to the existing lane vector,
and stores it back.

For Q1 the chunks are four lanes (quantity, price, discounted price, charge)
and two lanes (discount, count); sums beyond `p->sums` are zero and remain
zero.

`aigen_flow_io.result` is 64-byte aligned so the vector lanes do not cross
cache-line boundaries.

The important finding is that jitkit's native `default<O3>` already
SLP-vectorizes the scalar direct IR into the same 4+2 chunk shape as a
scalar-select packed variant: both emit the same1936-byte object and hash.

The explicit packed candidate therefore uses the branchless vector mask to
avoid duplicate compare/select instructions and reduce the hot loop to
about35 instructions per row.

This is a compiler-pipeline interaction, not a claim that the packed
strategy changes arithmetic semantics.

## Code targets

| Boundary         | Files                                                                 |
| ---------------- | --------------------------------------------------------------------- |
| strategy/layout  | `include/aigen_flow.h`, `src/aigen_flow_codegen.c`                    |
| measurement/CLI  | `src/aigen_flow_bench.c`, `scripts/bench_flow.py`                     |
| decision/compare | `scripts/auto_plan.py`, `scripts/compare_flow.py`                     |
| regressions      | `tests/test_flow_kernel.c`, `tests/test_auto_plan.py`                 |
| finite model     | `docs/models/group-pipeline/GroupPipeline.tla`, `scope.json`, `*.cfg` |

## Verification gates

The finite model now tracks `packedPos` and eight-lane `packed` values
beside direct and masked. Design and implementation runs both complete125
distinct states with0 pending states.

`DropMask` accumulates ineligible row6 and `MisplaceLane` swaps price/count
lanes; both violate `PackedPrefix`. The correct model reruns and passes.

Implementation receipts bind exact source hashes and map `PackedBatch` to
`aggregate FLOW_PACKED + splat_bool`.

Kernel tests cover generic/native direct, masked and packed for Q1, Q6 and a
custom DAG at0/1/7/2047/2048/2049/4096/4097 rows.

They replay the selected tail mutation and mutate the actual LLVM
`packed.lane` insert index from0 to1 before `jitkit_add_module`; the exact
output changes.

The existing group-stride mutation is replayed for both direct and packed.
Pure C, native lane, Fil-C, ASAN/UBSAN, Zig release-flow, Python tooling,
join policy and existing regression gates pass.

## Decision log

1. Filtering was rejected before implementation: the receipt shows98.59% of Q1
   rows are eligible, so a predicate branch has almost no work to skip and adds
   mispredict risk. The optimization instead reduces instructions and vector
   accumulator traffic on the hot path.
2. An initial scalar-select packed implementation compiled to a byte-identical
   object to direct under jitkit's native O3 pipeline (same1936-byte object and
   hash), so it was rejected as a duplicate candidate. The direct object's SLP
   vectorization explains why the earlier `opt -O3` diagnostic without target
   data layout was misleading.
3. Three packed lowering variants were compared before the grid. A single
   8-lane512-bit vector was slower at about23ms single-shot; a branchy
   vector-select variant was about17.7ms; the branchless4+2 mask variant was
   about16.5ms single-shot and was selected for the full grid. The rejected
   variants remain recorded here; final grid evidence is the receipt pair.
4. Final grids compare direct and packed with21 alternating visits at core16.
   SF1: direct18.231841ms, packed16.410909ms (packed9.99% faster; auto-plan
   reports direct11.10% slower). SF2: direct36.358756ms, packed32.781780ms
   (packed9.84% faster; auto-plan reports direct10.91% slower). Relative MAD is
   below0.0034 for every candidate and both hosts are quiet.
5. The first SF2 DuckDB comparison was unresolved because the post-run quiet
   check saw cpu16 idle0.905 below0.95. Its raw receipt remains archived as
   `flow-compare-sf2-unquiet.json`; it is not used for the final claim. The quiet
   rerun is eligible.
6. Final user-region perf medians are48,893,652 cycles/204,241,188 instructions
   at SF1 and97,719,272/408,330,862 at SF2, or34.033 instructions/row and
   IPC4.177/4.179. Counters include host batching and do not prove optimal
   cache or memory bandwidth utilization.
7. Complete C startup medians are359.3/695.3ms including load, admission,
   oracle and warmup; compile CPU is14.67/14.74ms and object size is1960
   bytes. These are recorded separately from query execution and are not an
   end-to-end startup claim.

Authoritative files are under `docs/receipts/flow-packed-q1-2026-12-17/`:
final `flow-grid-sf1.json`/`flow-grid-sf2.json`, their `flow-plan-*.json`,
final `flow-compare-sf1.json`/`flow-compare-sf2.json` and the

retained unresolved `flow-compare-sf2-unquiet.json`. Eight
`docs/receipts/formal-flow-packed-*-2026-12-17/` directories preserve design
and implementation good/mutation/rerun evidence.

DuckDB executes complete Q1 over an in-memory exact DECIMAL table; ai-gen
executes complete Q1 over compact encoded SoA.

SQL dispatch/fetch and encoded loads/batching are timed; parsing, loading,
compilation, oracle and warmup are excluded for both.

This establishes one bounded Q1 specialization, not an advantage across
general schemas, open-domain grouping, join workloads or all database
engines.
