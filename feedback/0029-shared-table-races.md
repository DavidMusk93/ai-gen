---
id: "0029"
title: "A shared table cannot be built by several workers: key partitioning does not partition the chains"
status: done
priority: P1
area: [join, parallelism, verification]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Remove both duplications (build and probe) by separating the phases over one shared table"
compat: "Kernel gains a probe-side partition flag; the grid gains shared2/shared4 with a phase barrier, marked serial-only because concurrent builders race. Model gains S5."
---

## Summary

The design the private-table result pointed at (`feedback/0028`) is
implemented: one shared table, phase one builds it cooperatively, a barrier,
phase two probes disjoint row ranges read-only -- so neither the build

nor the probe is duplicated.

It is **exact with one builder and wrong with two**: `shared2` loses 4 groups,
`shared4` loses 0-4 depending on the round.

| Candidate (SF1, cc, capacity 1,048,576)                      | exactness                                           |
| ------------------------------------------------------------ | --------------------------------------------------- |
| shared2, two builders                                        | 4 groups differ from the reference                  |
| shared4, four builders                                       | 0-4 groups differ                                   |
| shared2/shared4 with `JOIN_SERIAL=1` (one builder at a time) | **exact**, 178.51 / 190.44 ms, relMAD 0.000 / 0.012 |

The cause is S5, now in the model:

```text
key partitioning splits KEYS, not CHAINS.
key A (builder 0) and key B (builder 1) hash to the same initial slot,
both walk the same linear-probing chain, both write it -> one insert is lost.
```

`scripts/formal_join.py` enumerates this: **1,920 chain conflicts** across
6 (capacity, writers) configurations, so it is a property of the design, not a
flaky race that a retry would hide.

## Why the design cannot simply be "made thread-safe"

| Fix                                                                     | Cost                                                                                                                                                                                                         |
| ----------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| one builder (serial phase 1)                                            | the design's own timings: 178 ms at 2 workers, no gain over parallel2                                                                                                                                        |
| locks around chains                                                     | a lock per insert on a 726k-group table; probe stays read-only, so the win shrinks to build, which is the cheap side                                                                                         |
| partition the **slot space** and confine probing to a partition's range | correct and lock-free, but the chain emitter's bound changes from "mask" to "partition base + size", and probing must wrap inside the partition; a state-machine change that needs its own model entry first |

The third option is the only one that keeps the design's point, and it is the next
step.

## Decision log

| Date       | Decision                                                                                                                                                                                                                  |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Keep shared2/shared4 in the grid, rejected with the reason "shared-table build races with N builders (exact with JOIN_SERIAL=1)" rather than deleted: the constraint stays visible and the serial run stays reproducible. |
| 2026-12-17 | Add S5 to the model with a mutation-checked count (1,920 conflicts), because "it looked exact once" is how a race ships.                                                                                                  |
| 2026-12-17 | Do not report the serial timings as a candidate: they are one builder, which is exactly the configuration the design was meant to avoid.                                                                                  |
| 2026-12-17 | Next: slot-range partitioning with probing confined to the partition (model: S6 -- a probe must search the partition that owns the key's initial slot, and no other).                                                     |
