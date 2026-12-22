---
id: "0041"
title: "Two thirds of the build phase is random slot access, and that is the number a radix build has to beat"
status: done
priority: P1
area: [join, build, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Measure the build's access cost before writing a three-pass radix build"
compat: "plan gains build_seq_slots (diagnostic); the bench exposes AIGEN_BUILD_SEQ so the phase split can compare build-only. Grid carries shared4_slots_buildseq, wrong by construction."
---

## Summary

`feedback/0040` showed prefetch does not help the build, and named layout as
the remaining lever.

Before writing a three-pass radix build, measure what it can win: run the
**build phase alone** (the bench's phase split) with hash slots and with
sequential slots.

| SF1, bench phase split, 3 runs each          | build phase              |
| -------------------------------------------- | -----------------------: |
| hash slots (what we do)                      | 44.35 / 47.74 / 54.44 ms |
| sequential slots (diagnostic, wrong results) | 17.63 / 17.72 / 17.08 ms |

**~30 ms of the ~48 ms build is random-access cost -- 63% of the build phase, ~20% of
the single-threaded kernel.** That is the ceiling for any build-layout change, and it
is large enough to be worth a design.

## What a radix build costs, from the same numbers

| Step                                                               | Estimated cost at SF1                                     |
| ------------------------------------------------------------------ | --------------------------------------------------------- |
| pass 1: predicate + slot per row, bucket counts                    | one sequential stream over 24 MB of build columns         |
| pass 2: same work, scatter 726k keys + carried (12 B) into buckets | one more stream + 8.7 MB of writes                        |
| pass 3: insert bucket by bucket                                    | sequential table writes, the part we want                 |
| net                                                                | roughly 10 ms of extra streaming against ~30 ms of misses |

So the expected net is ~+13% of the kernel, and it is a *three-pass* design whose passes
each re-evaluate the build predicate. The two possibilities that make it cheaper:

1. **carry the predicate result** from pass 1 in a bitmask instead of re-evaluating it;
2. **bucket by the slot's high bits inside the worker's own range**, so each bucket
   writes a contiguous span of the table (which is what makes pass 3 sequential).

Both are in the design before any code is written, because `feedback/0040` showed how
easily the added instructions eat the saved misses.

## The grid arm says the same thing, noisily

`shared4_slots_buildseq` (whole-run diagnostic) measured 74.04 vs 77.86 ms
and 46.15 vs 55.60 ms in two rounds -- the direction agrees, the magnitudes
do not, and it conflates the build win with the probe no longer

finding its keys. That is why the phase split above is the number this
decision rests on.

## Decision log

| Date       | Decision                                                                                                                                                |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Use the phase split, not the whole-run diagnostic, as the ceiling: one isolates the build, the other mixes in a broken probe.                           |
| 2026-12-17 | Keep `build_seq_slots` as a diagnostic only (never ranked), with `AIGEN_BUILD_SEQ` as the hook the bench uses.                                          |
| 2026-12-17 | Write the radix build next with the predicate bitmask carried from pass 1: re-evaluating it three times is the most likely way to lose the 30 ms again. |
