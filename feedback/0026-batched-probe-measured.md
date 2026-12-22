---
id: "0026"
title: "Batched probe: modelled, gated, measured, rejected -- 40% slower than the scalar parallel arm"
status: done
priority: P1
area: [join, measurement, verification]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Test the memory-level-parallelism lever without paying for it in timeouts: model first, gate second, measure third"
compat: "Adds S3 to the model, batch cases to the kernel gate, and plan.batch (1..8) to the join kernel; no default changes."
---

## Summary

Batched probe (8 lanes per iteration: one key/slot/prefetch phase, then eight
chain resolutions) is implemented and **rejected by measurement**:

| Candidate (SF1, 21 paired rounds, cc) | median        | relMAD | verdict             |
| ------------------------------------- | ------------: | -----: | ------------------- |
| baseline (1 partition, 1 lane)        | 163.89 ms     | 0.071  | dominated           |
| **parallel2**                         | **101.96 ms** | 0.094  | carried             |
| parallel2 + batch8                    | 142.79 ms     | 0.068  | **+40.0%, dropped** |
| parallel4                             | 100.46 ms     | 0.313  | unstable            |
| parallel4 + batch8                    | 185.50 ms     | 0.295  | unstable            |

The lever was aimed by the cost split (probe is two thirds, latency-bound)
and it still loses: at a load factor of ~0.7 a chain is one or two slots, so
eight lanes of lookahead add eight blocks of control flow and

register pressure without hiding a miss worth hiding. This is the same shape
as prefetch (0015) and the runtime filter (0014) -- the third measured
rejection of a latency lever on this workload.

## What made this round cheap instead of expensive

The previous latency rounds were discovered by timeouts. This one was gated first:

| Layer                            | What it caught                                                                                                                   |
| -------------------------------- | -------------------------------------------------------------------------------------------------------------------------------- |
| model (`S3`)                     | a batched window must visit every row exactly once, tails included; the lane-guard mutation is detected 84 times                 |
| kernel gate (`batch=1,2,4,8,16`) | **three insert-point bugs in 0.24 s**: IR emitted into a terminated block (twice) and a branch to a block that did not exist yet |
| grid                             | the verdict above, with relMAD on every candidate                                                                                |

The gate's failure messages named the exact block (`latch`, `probe.row`) and the
instruction that had been appended after a terminator. The same bugs found by
measurement would have cost a compile-read-debug cycle per SF1 run.

## The model's new invariant

| Invariant | Meaning                                                                    | Mutation                                               |
| --------- | -------------------------------------------------------------------------- | ------------------------------------------------------ |
| S3        | a batched window processes every row exactly once, and never a phantom row | dropping the lane guard produces 84 phantom-row traces |

## Decision log

| Date       | Decision                                                                                                                                                                                                                                       |
| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Model and gate the window boundary before writing the emitter: a tail that is not a multiple of the batch is exactly where an off-by-one hides.                                                                                                |
| 2026-12-17 | Keep `plan.batch` in the ABI with default 1: the shape where it pays (a long chain, a large table) is a *different* plan, and the flag is how that plan will be measured.                                                                      |
| 2026-12-17 | Record the third latency-lever rejection together: prefetch, runtime filter, batched probe. On this workload the probe is already close to its floor; further gains have to come from the scan side or from the plan, not from more lookahead. |
| 2026-12-17 | Next: stop adding latency levers. The measured room is in the duplicated input scan that partitioning causes (each worker scans all rows), which is a plan-level fix, not an instruction-level one.                                            |
