---
id: "0043"
title: "Bucketed build input makes the build phase stable at ~42 ms, but the scatter still costs more than it saves"
status: done
priority: P1
area: [join, build, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Test the real radix shape (materialise key+predicate+carried in bucket order) without writing the scatter in IR first"
compat: "AIGEN_JOIN_HASH_MULT is now shared by the kernel and any harness that pre-orders rows; the bench materialises a 64-bucket build side under AIGEN_BUILD_PARTITION and reports partition_ns."
---

## Summary

`feedback/0042` showed a permutation array trades random writes for random
column reads.

This is the other shape: materialise key + build predicate + carried columns
in bucket order, so the kernel reads sequentially *and* writes within one
bucket's ~16K-slot span.

| SF1, phase split, repeats=3 | build phase                          | scatter cost                     |
| --------------------------- | -----------------------------------: | -------------------------------: |
| plain build                 | 48.27 / 105.17 / 68.41 ms            | -                                |
| bucketed input              | **40.50 / 40.84 / 44.52 / 42.85 ms** | 38.00 / 36.94 / 38.91 / 35.62 ms |

Both arms exact (`mismatched_groups: 0`).

Two results, one of them useful:

1. **the build half works, and it is not just faster but steadier**: 39.4-44.5 ms in
   four runs against 48-105 ms in three. The bucketed inserts walk a cache-resident
   span, so the build stops depending on where the hash happens to land.
2. **the scatter as written costs 36-39 ms for a phase that was ~48 ms**, dominated by
   allocating and first-touching ~24 MB of scratch (three arrays per run), not by the
   two passes themselves. Hoisting the column pointers out of the copy loop already
   cut it from 47 to 36 ms; the rest is page faults, which a harness that runs once per
   round pays every round.

So an end-to-end win needs the scatter **inside the kernel with buffers that are
allocated once**: the passes are cheap (two sequential streams over 24 MB), the
per-round allocation is not.

## Why this is not a kernel change yet

| Question                             | Answer from this measurement                                                                                                   |
| ------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------ |
| does bucket-ordered insertion pay?   | yes: the build phase drops to ~42 ms and stops being erratic                                                                   |
| can the harness pay for the scatter? | no: 36 ms per round is more than the gain                                                                                      |
| what would?                          | the same two passes in the kernel, reading the build columns directly and writing scratch that is allocated once by the caller |

That is a well-scoped next change: pass 1 counts buckets, pass 2 scatters, pass 3
inserts, with the predicate result carried in a bitmask so it is evaluated once.

## Decision log

| Date       | Decision                                                                                                                                                                                                    |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Share the hash constant (`AIGEN_JOIN_HASH_MULT`) between the kernel and the harness instead of duplicating the multiply: a harness that buckets by a different hash would silently produce a useless order. |
| 2026-12-17 | Report the scatter cost separately and include the allocation in it: excluding it would make the experiment look like a win.                                                                                |
| 2026-12-17 | Do not ship the bucketed-input path as a candidate: it needs a caller that can afford the scatter, and no harness here is that caller yet.                                                                  |
| 2026-12-17 | Next: the in-kernel three-pass scatter with caller-allocated, reused scratch and a predicate bitmask from pass 1.                                                                                           |
