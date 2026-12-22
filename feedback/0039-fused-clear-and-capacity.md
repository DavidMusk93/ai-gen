---
id: "0039"
title: "Fusing the clear into the count pass pays 7.7% at SF1; a bigger table loses 21%"
status: done
priority: P1
area: [join, layout, capacity]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Two questions from feedback/0038: can the clear move out of the timed region, and does a lower load factor pay for itself"
compat: "io gains clear_on_count (a contract: the caller must not read the table after a run that sets it); grid gains shared2/4_slots_fused. Capacity stays a knob measured by --capacity, not a candidate."
---

## Summary

Two experiments, one positive and one that overturns an intuition.

### 1. Fused clear: 7.7% at SF1

The count phase already walks every slot, so it clears as it counts and the
round needs no `memset` at all.

The contract: after a run with `clear_on_count` set, the table is empty and
the caller must not read it -- which is exactly why timed rounds use it and
the exactness pass does not.

| SF1, 15 rounds, cc | shared4_slots_compact | shared4_slots_fused | relMAD        | verdict                        |
| ------------------ | --------------------: | ------------------: | ------------: | ------------------------------ |
| SF1                | 53.81 ms              | **49.67 ms**        | 0.059 / 0.089 | **7.7% faster**, both eligible |
| SF2                | 113.04 ms             | 111.29 ms           | 0.056 / 0.072 | 1.5%, inside noise             |

The saving is proportional to how much of the run the clear was: 28 MB of 1M slots at
SF1 against a 54 ms kernel, versus 88 MB at SF2 against a 113 ms kernel -- the table
grows with the data, so the fraction does not.

The gate found a real bug before the measurement did: with epoch mode on,
clearing the key alone leaves the slot *occupied*, because emptiness is
epoch-defined.

The fused clear now invalidates the epoch too, and the case asserts both
`groups_seen == gathered groups` and `zero slots left`.

### 2. A bigger table is slower, not faster

The intuition: at 69% load the chains average ~2.6 steps, so doubling the capacity
would halve the chains. Measured on the same data and candidate:

| SF1, 15 rounds, cc    | capacity 1,048,576 (69% load) | capacity 2,097,152 (35% load) |
| --------------------- | ----------------------------: | ----------------------------: |
| shared4_slots_compact | **53.81 ms** (relMAD 0.059)   | 65.11 ms (relMAD 0.063)       |

**21% slower.** Shorter chains do not pay for doubling the random-access
footprint: the probe's cost is dominated by touching a table that no longer
fits where it did.

The policy's 1.3x capacity margin (`feedback/0036`) is therefore not
conservative -- it is close to the right place, and "just add memory" is the
wrong reflex for this kernel.

## Decision log

| Date       | Decision                                                                                                                                                                                                                |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Fused clear is a harness contract, documented in the io header where the flag lives, because the failure mode (reading a cleared table) is silent.                                                                      |
| 2026-12-17 | Keep the exactness pass on `clear_on_count = 0`: a kernel that clears while counting cannot also be the kernel whose table you inspect.                                                                                 |
| 2026-12-17 | Capacity stays a knob, not a candidate: every arm must see the same table size, and the question "is 2x better" is answered by running the grid at 2x, not by adding an arm that competes on a different configuration. |
| 2026-12-17 | Do not promote fused into the policy yet: 7.7% at SF1 and 1.5% at SF2 is one measurement each, and the policy's job is to encode settled results.                                                                       |
| 2026-12-17 | Next: the build side proper (two-phase build with a sorted run, or a build-side bloom), now that the clear no longer eats the smaller-but-real share of the timed region.                                               |
