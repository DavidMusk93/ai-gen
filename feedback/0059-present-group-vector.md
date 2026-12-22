---
id: "0059"
title: "Present-group specialization for vector accumulation"
status: done
priority: P1
area: [plan, codegen, perf, tools, formal]
created: 2026-12-18
updated: 2026-12-18
target_gain: "Specialize vector accumulators on groups present in admitted raw data"
compat: "direct, masked and packed keep full fixed-domain groups"
---

# Present-group specialization for vector accumulation

## Summary

The fixed-domain Q1 plan has six groups, but the admitted raw data contains
rows for only four: groups1 and5 never occur. Generating accumulators and
group masks for absent groups does dead work every row.

During prepare, the vector code generator now scans the immutable admitted
raw group columns, records the present group indices, and emits accumulators
and masks only for them.

The scan cost is included in prepare/startup wall, not query execution.

This is a data-dependent JIT specialization on schema/domain presence, not a
precomputed aggregate: every row is still decoded, filtered and reduced in
timed execution.

On the physical host, Q1 falls from about11.6ms to6.75/13.47ms on the paired
grid, with instructions per row from9.811 to5.686 and package observations
about97% lower than DuckDB.

Q6 has one group and remains at its cache-tiled vector performance.

| Grid median ms | SF1 Q1 | SF2 Q1 | SF1 Q6 | SF2 Q6 |
| -------------- | ------ | ------ | ------ | ------ |
| direct         | 18.328 | 36.356 | 11.039 | 22.226 |
| packed         | 16.513 | 32.701 | 11.808 | 23.822 |
| vector         | 6.750  | 13.469 | 2.437  | 5.673  |

Vector relative MAD is0.00744/0.00263 for Q1 and0.02635/0.00816 for Q6; all
four grids are quiet-host eligible. Auto-plan carries vector for both queries
at both scales.

| Complete query comparison | ai-gen ms | DuckDB2.0.1 ms | ratio    |
| ------------------------- | --------- | -------------- | -------- |
| Q1 SF1 vector             | 6.830710  | 248.037630     | 0.027539 |
| Q1 SF2 vector             | 13.543145 | 491.887317     | 0.027533 |
| Q6 SF1 vector             | 2.794853  | 23.860378      | 0.117134 |
| Q6 SF2 vector             | 5.818700  | 45.938372      | 0.126663 |

Q1 exact SUM/COUNT and strict C/IR means pass; maximum external AVG deltas
are 6.938894e-18/7.275958e-12. Q6 exact revenue atoms/count remain
1,231,410,782,283/114,160 and 2,460,935,814,185/227,679.

All four comparisons are quiet-host and timing-stable eligible.

| Observed energy, joules | SF1 ai-gen | SF1 DuckDB | SF2 ai-gen | SF2 DuckDB |
| ----------------------- | ---------- | ---------- | ---------- | ---------- |
| Q1 package              | 0.956113   | 33.057533  | 1.950068   | 65.570694  |
| Q1 DRAM                 | 0.120901   | 3.852892   | 0.245275   | 7.632680   |
| Q6 package              | 0.410949   | 3.197258   | 0.835508   | 6.219100   |
| Q6 DRAM                 | 0.052051   | 0.389309   | 0.110833   | 0.751077   |

Q1 package observations are97.11%/97.03% lower; Q6 package observations are
87.15%/86.57% lower. All four energy stability gates are eligible.

RAPL includes package background, idle and ai-gen IPC; package and DRAM are
separate domains and are not added.

## Architecture / Flow

```text
graph: flat
[admitted immutable AIGFLOW1 data] -> [prepare scan: raw group presence]
                                                  |
                                [present group list; absent groups omitted]
                                                  |
                     [2048-row cache tile -> 8-row vector group accumulators]
                                                  |
                       [freeze passthru -> merge-masked vpaddq per atom]
                                                  |
                     [batch lane reduce + scalar tail -> exact result]
                                                  |
                       [21 pairs -> auto-plan -> 11 DuckDB pairs]
```

`collect_groups` scans only the raw group columns (fast path for two byte
columns; generic fallback otherwise) during code generation.

It records the present group indices and builds accumulators and masks only
for them.

For Q1 the scan finds groups0,2,3,4; the single sum chunk uses four
groups×six sums=24 accumulators within32 zmm registers and no spills.

Length5 fixtures and randomized plans exercise absent groups against the C
oracle.

## Code targets

| Boundary            | Files                                                                 |
| ------------------- | --------------------------------------------------------------------- |
| group scan/chunking | `src/aigen_flow_codegen.c` (`collect_groups`, `aggregate_vector`)     |
| strategy/API        | `include/aigen_flow.h`                                                |
| measurement/CLI     | `src/aigen_flow_bench.c`, `scripts/bench_flow.py`                     |
| decision/compare    | `scripts/auto_plan.py`, `scripts/compare_flow.py`                     |
| regressions         | `tests/test_flow_kernel.c`                                            |
| finite model        | `docs/models/group-pipeline/GroupPipeline.tla`, `scope.json`, `*.cfg` |

## Verification gates

The finite model adds `SkipPresentGroup`: omitting a group whose raw rows
exist must violate `VectorPrefix`.

Design and implementation good runs complete81 states with0 pending;
`SkipPresentGroup`, `DropVectorTail`, `DropVectorMask`,
`MisplaceVectorLane`, `DropTail`, `AliasStride`, `DropMask` and

`MisplaceLane` all fail their intended invariants and the correct model
reruns.

Kernel tests cover lengths0/1/5/7/2047/2048/2049/4096/4097 (length5 omits
raw groups), generic/native direct/masked/packed/vector, 15 randomized plans
over 120 JIT lanes, production tail mutation and actual LLVM

vector.active replay. Pure C, native lane, Fil-C, ASAN/UBSAN, Zig
release-flow, Python tooling, join policy and existing regression gates
pass.

## Decision log

1. Raw group presence in SF1 is [1478493,0,38854,3004998,1478870,0]; absent
   groups1 and5 are safely omitted because no row can update them. Skipping any
   present group is rejected by the model mutation.
2. Before this specialization Q1 vector was11.612/23.163ms with58.9M
   instructions at SF1; after scanning present groups it is6.750/13.469ms with
   34.1M instructions per SF1 run. Q1 instructions/row fall9.811→5.686.
3. The prepare scan of6M rows adds about3ms to prepare wall; final prepare wall
   is52.0/52.3ms Q1 and24.2/28.7ms Q6, startup wall383.9/711.4ms Q1 and
   245.9/478.9ms Q6. These are excluded from query execution like compilation;
   this data-dependent specialization boundary is explicit.
4. Group-major sum chunking was prototyped and rejected: it reduced Q1
   instructions from58.9M to57.2M but cycles stayed about33.3M (time11.51ms),
   so it was reverted and retained only in this decision record.
5. User-region perf medians are19,713,745/38,988,285 cycles and
   34,121,349/68,216,158 instructions on Q1 (IPC1.731/1.750,5.686
   instructions/row); Q6 is8,052,657/16,783,151 cycles and
   11,203,117/22,397,228 instructions (1.867/row). Counters include host
   batching and do not prove optimal CPU/cache/memory utilization.
6. All final comparisons pass timing, quiet-host and energy stability gates;
   Q6 SF1 energy is now eligible (relMAD0.0697/0.0879) unlike the prior run.

Authoritative files are under `docs/receipts/flow-presence-2026-12-18/`:
final grids, plans, DuckDB comparisons and startup data.

Ten `docs/receipts/formal-flow-presence-*-2026-12-18/` directories preserve
design/implementation good/mutation/rerun evidence.

This advances the cache-tile and CPU-pipeline specialization for the two
measured queries.

It does not establish general-schema coverage, multi-thread ai-gen, or an
end-to-end startup advantage; mem allocator work remains a separate next
iteration.
