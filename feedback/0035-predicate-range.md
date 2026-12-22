---
id: "0035"
title: "Skipping the rows a sorted predicate column cannot match is exact, but clustering by it costs more than it saves"
status: done
priority: P1
area: [join, scanning, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Attack the scan side: ~49% of probe rows die in the date predicate"
compat: "Grid gains shared2/4_slots_range (S7): the first passing row is a lower bound found by binary search on a non-decreasing predicate column. The guard refuses an unsorted column instead of dropping matching rows."
---

## Summary

The probe spends most of its time on rows that die in `l_shipdate > cutoff`.

If that column is sorted, the first passing row is a lower bound and
everything before it can be skipped -- no per-block metadata, no format
change, just a binary search and the row window the kernel already honours

(S4).

| SF1, 15 rounds, cc                    | candidate             | median       | relMAD | exact |
| ------------------------------------- | --------------------- | -----------: | -----: | ----- |
| orderkey-clustered file (what we had) | shared4_slots_compact | **54.90 ms** | 0.079  | yes   |
| orderkey-clustered file               | shared4_slots_range   | **refused**  | -      | -     |
| shipdate-clustered file               | shared4_slots_compact | 115.66 ms    | 0.165  | yes   |
| shipdate-clustered file               | shared4_slots_range   | 145.54 ms    | 0.298  | yes   |

Two things are proven and one is decided:

1. **the guard works**: on the unsorted (orderkey-clustered) file the range
   candidate is refused with "the probe predicate column is not sorted, so a range
   would drop matching rows" -- it does not silently return a partial answer;
2. **the skip is exact**: on the sorted file both arms are exact, so skipping the
   rows before the lower bound drops nothing that matches;
3. **it does not pay**: clustering the probe by `l_shipdate` costs ~2x on the join
   (54.90 -> 115.66 ms for the same arm), because `l_orderkey` becomes random and
   every probe jumps to a cold table line. The skip recovers part of that at best
   -- one run showed 96.41 -> 82.68 ms, the repeat showed the opposite direction
   (relMAD 0.298, not usable) -- and never below the unclustered 54.90 ms.

**Decision: keep the orderkey clustering; the date-skip is not worth a second file
layout.** The scan side is not addressable by sorting for this query, because the
column that decides the predicate is not the column that decides the join.

## Why the earlier run looked like a win

The first pair (96.41 vs 82.68) was taken with relMAD 0.127 on the pruning
arm and was the only run in which pruning won.

Repeating the same pair minutes later produced 115.66 vs 145.54 (relMAD
0.165 / 0.298) -- the machine moved, and the direction moved with it.

One run agreeing with the hypothesis is not evidence; the repeat is what
turned this into a decision.

## Decision log

| Date       | Decision                                                                                                                                                                              |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Implement the guard before the feature: the first version of the candidate would have been "assume sorted", which silently returns wrong answers on the file we actually use.         |
| 2026-12-17 | Model S7 with a mutation: an unsorted column that the check accepts is a failure, and the model reports 3 such acceptances for a shuffled list, so the check cannot pass by accident. |
| 2026-12-17 | Report the rejection with the two-file comparison, not with the first pair: 82.68 ms looked like a 14% win until the repeat.                                                          |
| 2026-12-17 | Next: SIMD predicate + compaction on the probe (the one single-table lever not yet applied here), which does not need a second layout.                                                |
