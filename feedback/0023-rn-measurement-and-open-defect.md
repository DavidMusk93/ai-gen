---
id: "0023"
title: "rn measurement: parallel2 is 1.69x over baseline; the bench's partitioned arm is disabled until verified"
status: done
priority: P0
area: [measurement, join, verification]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Move measurement to a stable host, take the first verified parallelism number, and quarantine the arm that is not verified"
compat: "JOIN_PARTITIONS in aigen_join_bench now refuses with a pointer to the verified path."
---

## Summary

Measurement moved to `rn` (3 cores, 3.3 GB free, Debian 12, LLVM 14 installed),
which is quiet compared with `cc`. The first verified parallelism result:

| Candidate (SF1, 1.5M orders x 6M items, 21 paired rounds, rn) | median       | relMAD | verdict           |
| ------------------------------------------------------------- | -----------: | -----: | ----------------- |
| baseline (1 partition)                                        | 146.52 ms    | 0.038  | dominated         |
| **parallel2**                                                 | **86.94 ms** | 0.034  | **winner, 1.69x** |
| parallel4                                                     | 90.41 ms     | 0.028  | dominated by 4.0% |

`auto_plan.py` resolved the round: `q3/parallel2/O3` carried, baseline dropped at
88.5% slower. Every candidate was stable (relMAD <= 0.04), which is what makes this
a decision rather than another anecdote.

The shape of the result is the point: **2 partitions beat 4** on a 3-core host.
Oversubscribing a shared machine costs more than the extra workers return, and the
loop said so without anyone picking a thread count.

## The defect this round found, and the quarantine

Driving the same partition count through `aigen_join_bench` (rather than the grid)
does not work:

| Path                           | SF0.1                        | SF1             |
| ------------------------------ | ---------------------------- | --------------- |
| grid (`src/aigen_join_grid.c`) | exact, stable                | exact, stable   |
| bench (`JOIN_PARTITIONS`)      | **72,620 mismatched groups** | does not return |

The bench's partitioned arm is therefore **disabled**: it exits 2 with a
pointer to the verified path.

Shipping a partitioned measurement from an arm that disagrees with the
reference would be worse than having no number at all, and the grid already
provides the verified one.

## What this round did not do

| Goal                                                                                   | State                                                            |
| -------------------------------------------------------------------------------------- | ---------------------------------------------------------------- |
| mirrored engine-config comparison for the join (ours N partitions vs DuckDB N threads) | not produced: the bench arm it needs is the one that is disabled |
| grid at capacity 2^21 to test the memory trade at SF1                                  | not run this round                                               |

## Decision log

| Date       | Decision                                                                                                                                                           |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-17 | Measure on rn; develop and gate on cc. The same kernel spans 2x across runs on cc, which no amount of rounds fixes.                                                |
| 2026-12-17 | Quarantine the unverified arm instead of debugging it in place: the grid is verified and the bench is not, so the honest move is to stop the bench from answering. |
| 2026-12-17 | Record the 1.69x with its relMAD and its host, and the parallel4 oversubscription as part of the result.                                                           |
| 2026-12-17 | Next: fix the bench's partitioned arm (it is the only path that can be paired against DuckDB in one script), then run the mirrored comparison on rn.               |
