---
id: "0038"
title: "Epoch-based table reset trades a sequential clear for a random load per probe, and loses"
status: done
priority: P2
area: [join, layout, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Remove the table clear from our own timed region: it is capacity*stride bytes per round that we charge ourselves"
compat: "io gains epochs/epoch; plan gains epoch_slots; gate covers epoch mode at 1/2/4 owners x compact 0/1; grid carries shared2/4_slots_epoch."
---

## Summary

The grid clears `keys + counts + sums` before every timed round -- 28 MB at
SF1, 88 MB at SF2 -- inside the region it measures.

The obvious fix is an epoch per slot: a slot is occupied iff
`epochs[slot] == epoch`, so a round starts by incrementing one integer
instead of writing the table.

It does not pay, and the reason is a swap of access patterns:

|               | clear (today)                                      | epoch                                                                   |
| ------------- | -------------------------------------------------- | ----------------------------------------------------------------------- |
| per round     | one sequential write of 28 MB (SF1) / 88 MB (SF2)  | one integer increment                                                   |
| per probe row | load `keys[slot]` (already needed for the compare) | load `keys[slot]` **and** `epochs[slot]` -- a second, random 4 B stream |

| Scale, 15 rounds, cc | shared4_slots_compact | shared4_slots_epoch | relMAD        |
| -------------------- | --------------------: | ------------------: | ------------- |
| SF1                  | 62.31 ms              | 75.74 ms            | 0.160 / 0.202 |
| SF2                  | 172.88 ms             | 219.23 ms           | 0.314 / 0.348 |

Both scales point the same way and neither is margin-qualified: the host was noisy
(relMAD 0.16-0.35). Recorded as **indicative rejection with a consistent direction in
two scales**, not as a ruled margin.

## Why the trade is the wrong way round

A clear is *sequential* over a table that will be written next anyway (so
its lines are warm), while the epoch test adds a *random* load per probe
row: 6M at SF1, 12M at SF2.

Sequential megabytes are cheap; random 4-byte loads on the probe's critical
path are not.

## The variant that would keep the win, and why it is not obvious

The count phase already walks every slot to count occupied ones, so it could clear as
it counts -- fusing the reset into a pass that happens anyway.

| Obstacle                                                                                     | Why it blocks the naive version                                           |
| -------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------- |
| the harness reads the table *after* the kernel returns (exactness check, gathering, digests) | a clear inside the count pass erases the result before anyone can read it |
| the bench path does the same                                                                 | same problem, second harness                                              |

So the fused clear needs an explicit "the caller has taken a copy" contract, which is
a harness redesign rather than a kernel flag. Recorded as a next step, not as a fix.

## Decision log

| Date       | Decision                                                                                                                                                  |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Keep the epoch arm in the grid and the mechanism in the kernel: it is exact (gate: 1/2/4 owners x compact 0/1) and it documents the trade with a receipt. |
| 2026-12-17 | Report it as indicative, because relMAD 0.16-0.35 cannot rule a 20% difference on this host even when two scales agree.                                   |
| 2026-12-17 | Do not switch the default: the measured direction is against it, and the default must be the measured winner, not the more interesting idea.              |
| 2026-12-17 | Next: either the fused clear with a copy contract, or the build side (54-60 ms of 150 ms single-threaded, and no layout change has touched it yet).       |
