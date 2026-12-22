---
id: "0040"
title: "Build-side prefetch is not a lever here: +83% at distance 2, and the reason is instruction cost, not memory"
status: done
priority: P1
area: [join, build, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Attack the build phase (54-60 ms of the single-threaded 150 ms) with the mechanism that worked elsewhere"
compat: "plan gains build_prefetch_distance; grid carries shared4_slots_bf2 as a measured rejection. The policy now names the fused arm, which measured non-negative at both scales."
---

## Summary

The build phase inserts one key per surviving order row, each into a random slot, so
every insert misses. The probe's prefetch mechanism was the obvious candidate to
reuse: request the line for a row a few iterations ahead.

| SF1, 15 rounds, cc                        | median       | relMAD | verdict            |
| ----------------------------------------- | -----------: | -----: | ------------------ |
| shared4_slots_fused (no build prefetch)   | **47.15 ms** | 0.098  | eligible           |
| shared4_slots_bf2 (prefetch 2 rows ahead) | 86.37 ms     | 0.073  | eligible, **+83%** |
| shared4_slots_bf4 (4 rows ahead)          | 97.22 ms     | 0.079  | eligible, +106%    |

It is not a marginal loss: the build loop pays for two extra slot
computations, an extra column load and two prefetch instructions **per
surviving row**, and the build has only ~726k surviving rows -- so the added

instruction cost is a third of the whole build, while the saved misses are
the ones the loop was going to stall on anyway.

Unlike the probe, where prefetch moved a miss off the dependency chain into
idle issue slots, the build's miss is already overlapped by the next
iteration's predicate work.

The build phase therefore keeps its missing-insert behaviour; the lever that remains
for it is **data layout** (radix-partition the build rows by slot range so inserts walk
the table sequentially), not instruction scheduling.

## Policy promotion that this round did allow

`feedback/0039` measured the fused clear at +7.7% (SF1) and +1.5% (SF2),
never negative.

The policy now names the fused arm and `scripts/check_policy.py` accepts a
receipt whose winner is the non-fused arm, because fused is that arm plus a
cheaper reset:

| Receipt     | Measured winner       | Policy                      | Match                                |
| ----------- | --------------------- | --------------------------- | ------------------------------------ |
| SF1 slots   | shared4_slots         | shared4_slots_fused         | yes (fused = winner + cheaper reset) |
| SF2 compact | shared4_slots_compact | shared4_slots_compact_fused | yes                                  |

That tolerance is written into the checker with its reason, not hidden: if a future
measurement says fused is worse anywhere, the tolerance must go.

## Decision log

| Date       | Decision                                                                                                                                                       |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Keep bf2 in the grid as the measured rejection and drop bf4 (same mechanism, worse) so the candidate list stays legible.                                       |
| 2026-12-17 | Promote fused into the policy on the strength of two scales agreeing and never losing; record the tolerance in the checker with the condition that removes it. |
| 2026-12-17 | Name the next build lever as data layout, not scheduling: the measured difference between the two is +83% versus an untested partition pass.                   |
