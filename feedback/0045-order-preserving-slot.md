---
id: "0045"
title: "An order-preserving slot makes the build 4-6x faster -- the hash was fighting the data's own order"
status: done
priority: P0
area: [join, build, layout]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Take the build's random-access cost (feedback/0041) without paying for a scatter, by choosing a slot function that follows the input's order"
compat: "plan gains low_hash (slot = key & mask); the gate runs twice (multiply-shift and low hash); the policy gains keys_sorted and only picks low hash when the table has room for every key."
---

## Summary

The build input is **sorted by the join key** (the orders export is
clustered by `o_orderkey`), and the slot function was
`(key * 2654435761) >> shift`, which scatters consecutive keys across the

whole table. Every insert then misses -- 63% of the build phase
(`feedback/0041`).

With `slot = key & mask` the slot follows the key's order, so a sorted build side walks
the table **in order**. No scatter, no scratch, no extra pass: the same columns, read
once, inserted sequentially.

| SF1, capacity 2,097,152, bench phase split, repeats=3 | build                        | probe                        |
| ----------------------------------------------------- | ---------------------------: | ---------------------------: |
| multiply-shift                                        | 144.97 / 183.38 / 117.52 ms  | 169.85 / 196.86 / 91.06 ms   |
| **low hash (`key & mask`)**                           | **22.50 / 29.05 / 29.63 ms** | **93.80 / 67.43 / 67.16 ms** |

Both arms exact (`mismatched_groups: 0`, and the gate runs the whole slot
suite twice, once per hash).

Whole-run grid at 21 rounds: 90.04 ms vs 71.75 ms, but relMAD 0.10/0.19 on a
loaded host, so the phase split above is the evidence and the whole-run
median is indicative.

**Build: 4-6x faster.** And the probe got faster too, which the hash change
alone does not explain -- until you notice the probe file is *also*
clustered by `l_orderkey`, so slot order follows row order on both sides.

The multiply-shift hash was actively destroying a locality the data already
had.

## The condition that must hold, and is checked

`key & mask` wraps. With 1.5M distinct keys and a 1,048,576-slot table, two keys share a
slot and chains grow to the point where the bounded probe reports a full table: wrong
answers, which the exactness gate rejects. So the decision needs:

| Requirement                             | Where it is enforced                                                         |
| --------------------------------------- | ---------------------------------------------------------------------------- |
| capacity >= distinct keys (with margin) | policy: `low_hash` only when capacity*1.0 >= groups*1.4                      |
| inputs clustered by the join key        | policy input `keys_sorted`, declared by the caller                           |
| exactness under both hashes             | gate runs the slot suite twice (`AIGEN_GATE_LOW_HASH=1` in `make test-lane`) |

## What this changes about the earlier conclusions

| Earlier finding                                 | Still true?                                                                           |
| ----------------------------------------------- | ------------------------------------------------------------------------------------- |
| 63% of the build is random access (0041)        | yes, and now removed at the source                                                    |
| bucketing the input stabilises the build (0043) | yes, but no longer necessary: choosing the slot order is cheaper than sorting into it |
| the scatter costs what it saves (0044)          | yes -- and the reason it was needed was the hash, not the data                        |

That is the general lesson: **before paying for a reordering pass, ask whether the
existing order is being destroyed by your own addressing.** Here the answer was yes, and
the fix is one multiply removed.

## Decision log

| Date       | Decision                                                                                                                                                                    |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Keep multiply-shift as the default and low hash as an explicit choice: it is only correct when the keys fit the table and the caller declares sorted inputs.                |
| 2026-12-17 | Make `keys_sorted` a declared input rather than something the kernel sniffs: detecting sortedness costs a pass, and guessing it costs correctness.                          |
| 2026-12-17 | Run the gate suite for both hashes in `make test-lane`, so "exact under one hash" can never stand in for the other.                                                         |
| Date       | Next: with the build now ~25 ms at SF1, the probe (67-94 ms) is the whole remaining cost -- and it is also now mostly sequential, so its own layout question is open again. |
