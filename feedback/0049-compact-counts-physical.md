---
id: "0049"
title: "Compact counts pass admission and improve both physical-host scales"
status: done
priority: P0
area: [join, codegen, measurement, formal]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Reduce the dependent count update footprint from 8B to 4B"
compat: "Opt-in compact_counts and a separate counts32 ABI pointer; uint64_t remains the default."
---

## Summary

Timing correction: 0052 found early shared-table clearing in timed fused
arms. The historical numbers below are preserved and cannot support
correct-query performance claims.

Model and clear-disabled exactness evidence is separate. Use 0053 for
requalified counts and DuckDB comparisons; buffer/b8 timings need
correct-protocol remeasurement.

On the same quiet physical host, 21 alternating paired rounds change only
count width. Both scales pass the unchanged 3% margin and relMAD <= 0.10.

`auto_plan.py` carries `shared4_slots_lowhash_c32` forward at both scales.
It retains the uint64_t control within 10%; neither arm is removed.

| Scale / capacity | Control ms | counts32 ms | Reduction vs control | Paired ratio | Wins  |
| ---------------- | ---------- | ----------- | -------------------- | ------------ | ----- |
| SF1 / 2,097,152  | 26.032     | 25.068      | 3.71%                | 0.952        | 18/21 |
| SF2 / 4,194,304  | 53.140     | 50.537      | 4.90%                | 0.954        | 19/21 |

The planner reports leads of 3.85%/5.15%, using the winner as its
denominator. The table reports reductions using the control as denominator.

relMAD is 0.0120/0.0066 at SF1 and 0.0136/0.0085 at SF2; host load1 is
3.43..3.48 across 128 logical CPUs, and affinity is the same four physical
cores for both arms.

Four-thread, 11-pair DuckDB **2.0.1** comparisons also pass stability and
host gates: median paired ai-gen/DuckDB ratios are **0.774 at SF1** and
**0.868 at SF2**, with ai-gen winning 11/11 in each.

The query and comparison limits from 0048 still apply: two-table Q3 shape
without the customer predicate; each ai-gen outer arm is the median of three
grid visits; parallel top-10 is not checked against DuckDB, while

every group is checked against the C oracle.

Separate whole-process perf runs show cycles 8.838B -> 8.511B, instructions
11.669B -> 11.666B and cache misses 40.575M -> 31.371M. These include
loading, oracle, JIT and preparation.

They describe this process and cannot prove steady-state probe causation.

## Architecture / Flow

```text
graph: flat
[probe.rows <= UINT32_MAX] -> [plan-selected i32 count load/add/store]
                                         |
                                         v
                              [count/gather uses matching width]
                                         |
                                         v
                              [fused clear resets packed counts]
```

Counts start at zero for a whole run. A probe row contributes at most once;
split windows and phases share that run. The row bound therefore covers even
the worst case where every row joins one group.

Caller-supplied accumulated counts from a prior run are outside this
contract.

## Code targets

| Target                   | Change                                                                               |
| ------------------------ | ------------------------------------------------------------------------------------ |
| include/aigen_join.h     | compact_counts flag, separate uint32_t pointer and zero/bound contract               |
| src/aigen_join.c         | Whole-input admission bound                                                          |
| src/aigen_join_codegen.c | Shared typed count pointer/increment helper; typed fused clear                       |
| src/aigen_join_grid.c    | Opt-in arm, matching allocation/gather/reset; retain chronological samples           |
| tests/test_join_kernel.c | Boundary replay, packed canaries, exact scalar/b8 counts and clear                   |
| Makefile                 | Add narrow-count gates; repair ASAN missing plans object and execute join ASAN/UBSAN |
| docs/models/join-counts  | Finite model, mutation, source alignment, logs and state ledgers                     |

The grid previously sorted its only sample array in place. Statistics now
sort a copy; the receipt labels `samples_order=chronological`. This changes
evidence storage for both arms without changing timed execution.

Older sorted receipts cannot be used to reconstruct individual pairs.

Initial sorted exploratory measurements were 26.272/25.066 ms at SF1 and
53.079/51.077 ms at SF2; the final chronological run above determines this
decision.

## Verification gates

Correct TLC exploration passes before implementation and again with source
hashes. Removing admission fails `CountExact` (rows=4, visited=4, stored=0).

The real regression fails oversized admission before the guard, then passes
both boundary cases. That is an admission replay, not an observed 32-bit
production overflow.

See the model README for finite scope and excluded paths.

Physical-host `make test-lane`, `make verify`, `make check-policy` and the
executed join ASAN/UBSAN gate pass. Native tests, Fil-C 0.686, code-lint,
Markdown lint and the public-tree gate are required for this commit.

Receipts are `join-grid-counts-sf{1,2}-physical-2026-12-17.json`, their
auto-plan receipts, `compare-q3-sf{1,2}-t4-counts-duckdb2-2026-12-17.json`,
`join-perf-counts-physical-2026-12-17.json`, and the three model

receipts. They include host/config, tool versions and source/binary
identity.

## Decision log

1. Model admission before writing the compact count path; mutation must fail.
2. Keep the measured counts32 arm opt-in and advance it through auto-plan.
3. Keep the adaptive policy unchanged: its historical calibration uses smaller
   capacities and multiply-shift keys. These new receipts do not calibrate that
   different domain; `make check-policy` still validates its existing rules.
4. Evaluate the single-pass per-bucket build buffer next, with ownership/tail
   flush model and mutation before code. Keep all rejected shapes and numbers.
