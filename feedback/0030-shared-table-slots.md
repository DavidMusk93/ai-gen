---
id: "0030"
title: "Slot-range partitioning makes the shared table race-free: q3/shared4_slots wins at 52.08 ms, 1.94x over parallel2"
status: done
priority: P0
area: [join, parallelism, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Remove both duplications (build and probe) and stay lock-free"
compat: "Kernel gains a slot-partition mode (S6): chains confined to the owner's slot range. Grid carries shared2_slots/shared4_slots. Gate covers 1/2/4 owners."
---

## Summary

`feedback/0029` ended with one option that keeps the shared table's point: split the
table into contiguous slot ranges, give each range one owner, and confine probing
to the key's own range. That is implemented, gated and it wins.

| Candidate (SF1, cc, capacity 1,048,576, load 0.77, 21 rounds) | median       | relMAD | vs parallel2 |
| ------------------------------------------------------------- | -----------: | -----: | -----------: |
| parallel2 (key partitioning, duplicated probe scan)           | 100.79 ms    | 0.020  | 1.00x        |
| shared2_slots                                                 | 82.55 ms     | 0.044  | 1.22x        |
| **shared4_slots**                                             | **52.08 ms** | 0.086  | **1.94x**    |

`scripts/auto_plan.py` on the receipt: `carried_forward: q3/shared4_slots/O3`,
dropping shared2_slots (58.5% slower) and parallel2 (93.5% slower). Receipt:
`docs/receipts/join-grid-slots-2026-12-17.json`.

## The design

```text
table = capacity slots, split into partition_count contiguous ranges
        range size = capacity / partitions      (power of two)

build  (worker p): insert only if (first_slot >> shift) == p
probe  (worker p): first_slot -> its range is the only range searched,
                   chain wraps with `base | ((slot + 1) & (size - 1))`
```

| Property        | Why it holds                                                                                               |
| --------------- | ---------------------------------------------------------------------------------------------------------- |
| no shared write | each worker writes exactly one range, so no two builders touch the same slot                               |
| no lock         | the probe phase is read-only and runs after the barrier                                                    |
| complete        | a key's chain never leaves its own range, so the probe that owns the key's range finds it                  |
| bounded         | the probe cap becomes the range size, so a mis-sized table still returns a wrong answer instead of hanging |

Measured effect decomposition (SF1, single-threaded phases: build 54-60 ms,
probe 91-99 ms): the duplicated probe scan was the expensive side, and the
build is now split instead of duplicated, which is why the win is

close to the ~2x the `split_scan` diagnostic predicted (`feedback/0027`).

## The gate caught a real thing before measurement did

The first gate run for this design was **doubled** (2x counts at two owners,
4x at four): the gate did not give each worker a row window, so every worker
probed the whole input and added the aggregates once per worker.

The grid had the windows, so the grid was exact while the gate was not --
which is the good direction for a catch: the gate is where a design error is
supposed to surface, and it did, in 0.3 s.

The lesson is in the gate's comment, not just in this file.

## Decision log

| Date       | Decision                                                                                                                                                                                   |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-17 | S6 in the model, with a checked count: 1,164 crossings when the chain wraps over the whole table instead of the range, so a wrong wrap cannot pass unnoticed.                              |
| 2026-12-17 | `capacity / partitions` must be a power of two; the grid rejects the candidate with that reason instead of silently rounding (a range that is not a power of two cannot wrap with a mask). |
| 2026-12-17 | The 21-round receipt was taken at load 0.77 with all three arms eligible; the later full-candidate run was aborted at load 4.87 and is not used for anything.                              |
| 2026-12-17 | Next: paired DuckDB comparison at aligned threads with `shared4_slots` as the kernel arm.                                                                                                  |
