---
id: "0057"
title: "Expanded validation: complete Q1 and Q6, per-plan decisions, randomized plans"
status: done
priority: P1
area: [plan, codegen, perf, tools, formal]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Validate two complete TPC-H queries across scales and random plans"
compat: "Q1 packed baseline unchanged; Q6 plan uses exact TPC-H revenue formula"
---

# Expanded validation: complete Q1 and Q6, per-plan decisions, randomized plans

## Summary

Validation now covers two complete TPC-H queries, Q1 and Q6, at SF1 and SF2
on the same physical host, plus a deterministic randomized plan gate.

Q1 keeps `packed`; Q6 selects `direct`; auto-plan decides per plan instead
of choosing a global strategy.

Complete Q6 comparisons against DuckDB2.0.1 pass exact revenue atoms and
COUNT and cross-check the legacy Q6 receipts.

| Plan / scale | direct grid ms | packed grid ms | auto-plan |
| ------------ | -------------- | -------------- | --------- |
| Q1 SF1       | 18.243209      | 16.539235      | packed    |
| Q1 SF2       | 36.374156      | 32.834679      | packed    |
| Q6 SF1       | 11.066437      | 11.823634      | direct    |
| Q6 SF2       | 22.192698      | 23.696546      | direct    |

Q1 packed reduces time9.34%/9.73% versus direct (auto-plan reports direct
10.30%/10.78% slower). Q6 direct is6.40%/6.35% faster than packed, and
packed also emits a larger object (1208 versus960 bytes).

Both final grids are quiet-host eligible with timing relMAD below0.006.

| Complete query comparison | ai-gen ms | DuckDB2.0.1 ms | ratio    |
| ------------------------- | --------- | -------------- | -------- |
| Q1 SF1 packed             | 16.450411 | 249.515864     | 0.065929 |
| Q1 SF2 packed             | 32.701470 | 492.903392     | 0.066345 |
| Q6 SF1 direct             | 11.149185 | 23.784068      | 0.468767 |
| Q6 SF2 direct             | 22.222335 | 45.985822      | 0.483243 |

Q6 exact revenue atoms and counts are1,231,410,782,283/114,160 at SF1 and
2,460,935,814,185/227,679 at SF2, matching the legacy complete Q6 receipts
`q6-sf1-duckdb-r2.json` and `q6-sf2-duckdb-r2.json` exactly.

Q1 exact integer SUM/COUNT, strict C/IR means and the predeclared external
AVG bound still pass; maximum observed absolute deltas
are6.938894e-18/7.275958e-12.

| Observed energy, joules | SF1 ai-gen | SF1 DuckDB | SF2 ai-gen | SF2 DuckDB |
| ----------------------- | ---------- | ---------- | ---------- | ---------- |
| Q1 package              | 2.410089   | 35.009860  | 4.728321   | 68.646491  |
| Q1 DRAM                 | 0.280587   | 3.924649   | 0.557196   | 7.811109   |
| Q6 package              | 1.639217   | 3.415336   | 3.016899   | 6.177291   |
| Q6 DRAM                 | 0.191235   | 0.393929   | 0.374820   | 0.760701   |

Q1 package observations are93.12%/93.11% lower; Q6 package observations are
52.00%/51.16% lower. RAPL includes package background, idle and ai-gen IPC;
package and DRAM are separate domains and are not added.

These are not task-exclusive energy measurements.

## Architecture / Flow

```text
graph: flat
[Q1, Q6 and 15 random plans] -> [admission + C oracle]
                                             |
                          [native/generic direct/masked/packed lanes]
                                             |
                              [21 paired visits per query and scale]
                                             |
                             [auto-plan margin1% per plan]
                                             |
                     [Q1: packed; Q6: direct; 11 DuckDB pairs]
                                             |
                         [time + perf + separate package/DRAM]
```

`compare_flow.py` selects SQL and exactness comparator from the planner's
`q1_flow` or `q6_flow` prefix.

Q1 uses six integer reductions, three strict means and the exact DECIMAL
DuckDB table; Q6 uses one group, `SUM(price*discount)` in10000-scale atoms
and COUNT.

Both compare complete SQL against an in-memory exact DECIMAL DuckDB table
with one thread on the measured core.

The randomized gate builds15 deterministic valid plans over row counts
0,1,2,7,13,31,64,257,1023,2047,2048,2049,4095,4096,4097.

Plans vary DAG ADD/SUB/MUL expressions,0-4 predicates, group
counts1/2/3/6,1-8 sums and0-4 means.

Every plan is checked against the C oracle through all three strategies on
both generic and native targets,90 real JIT lanes total.

## Code targets

| Boundary            | Files                                                                      |
| ------------------- | -------------------------------------------------------------------------- |
| Q6 flow plan        | `src/aigen_flow_plan.c`                                                    |
| Q1/Q6 comparison    | `scripts/compare_flow.py`                                                  |
| randomized JIT gate | `tests/test_flow_kernel.c`                                                 |
| Q6 exact comparator | `tests/test_flow_tools.py`                                                 |
| evidence            | `docs/receipts/flow-validation-2026-12-17/` and `formal-flow-validation-*` |

## Verification gates

Pure C, native lane, Fil-C, ASAN/UBSAN, Zig release-flow, Python flow and
auto-plan tooling, join policy and existing regression gates pass.

The implementation-aligned finite model reruns125 distinct states with0
pending; `DropMask` and `MisplaceLane` still violate `PackedPrefix` and the
correct model passes again.

Implementation receipts bind current source hashes and the real LLVM
mutation replays remain in the kernel gate.

## Decision log

1. TPC-H Q6 revenue is `SUM(l_extendedprice * l_discount)`, not a discounted
   price formula. A transient `(1-discount)` experiment was rejected after
   checking the query definition and legacy Q6 receipts; final Q6 uses
   `price*discount` and matches legacy exact atoms/counts.
2. Q6 direct wins both scales by about6.4%, while Q1 packed wins by about10%.
   auto-plan therefore carries different strategies per plan; no global
   strategy replacement is justified.
3. The Q6 SF2 first grid ran while the host was not quiet and was marked
   unresolved; its raw `grid-q6-sf2.json` and `plan-q6-sf2.json` remain archived.
   The quiet rerun is `grid-q6-sf2-r2.json` and is used for the final claim.
4. Final-source Q1 and Q6 comparisons both pass quiet-host, timing stability and
   energy stability gates. Q6 user-region medians are33,208,051/66,318,980
   cycles and141,219,489/282,334,173 instructions (23.532 instructions per row);
   Q1 remains34.033 instructions per row.
5. Startup is measured separately: Q6 startup wall is241.3/472.2 ms with compile
   CPU10.29/10.22 ms and960-byte objects; Q1 startup is359.1/694.8 ms with
   compile CPU14.79/14.63 ms and1960-byte objects. These are not end-to-end
   startup claims.

Authoritative files are under `docs/receipts/flow-validation-2026-12-17/`:
Q1/Q6 grids, plans and comparisons, plus the retained unresolved Q6 SF2
files.

Four `docs/receipts/formal-flow-validation-implementation-*-2026-12-17/`
directories preserve the refreshed implementation-aligned TLC evidence.

This expands validation to two complete queries and deterministic randomized
plans at SF1/SF2. It does not establish general-schema coverage, larger-than-SF2
scaling, multi-thread ai-gen, or a universal database advantage.
