---
id: "0042"
title: "A permutation array is not radix partitioning: it trades random table writes for random column reads"
status: done
priority: P1
area: [join, build, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Take the 30 ms of build miss cost (feedback/0041) with the cheapest possible indirection before writing a three-pass scatter"
compat: "plan gains radix_build; io gains build_order; the bench builds a 256-bucket permutation under AIGEN_RADIX_BUILD and reports its cost as radix_order_ns."
---

## Summary

`feedback/0041` measured ~30 ms of the ~48 ms build as random-access cost. The
cheapest way to get bucket-ordered inserts is to hand the kernel a permutation and let
it read `build_order[i]` instead of row `i`.

It does not work, and the reason is a swap:

| What changes           | Effect                                                                                                                            |
| ---------------------- | --------------------------------------------------------------------------------------------------------------------------------- |
| table writes           | bucketed: each bucket writes a ~4096-slot span, so the writes are local                                                           |
| **build column reads** | **random**: `o_orderkey[order[i]]` jumps through the 6 MB key column, and that load feeds the hash, so it is on the critical path |
| extra work we now pay  | the permutation itself: **10.1-10.3 ms** per run at SF1                                                                           |

| SF1, phase split, 3 runs each, repeats=3 | build phase              |
| ---------------------------------------- | -----------------------: |
| plain order                              | 43.47 / 74.72 / 44.75 ms |
| radix order (permutation)                | 55.09 / 47.53 / 95.90 ms |
| radix ordering cost (separate)           | 10.14 / 10.29 / 10.29 ms |

Both arms stay exact (`mismatched_groups: 0`), so the comparison is real; the run-to-run
spread is large (the 74.72 and 95.90 outliers), but the ordering cost is not noise and
the median direction is against the change.

## Why the real design is different, and what it must do

The three-pass radix build does not read columns in a permuted order: it
**scatters** into a contiguous scratch (keys + carried), so pass 3 reads
sequentially *and* writes locally.

The permutation array only buys the second half, which is why it loses.

| Pass                                | Reads                     | Writes                                         |
| ----------------------------------- | ------------------------- | ---------------------------------------------- |
| 1: predicate + slot + bucket counts | columns, sequential       | 256 counters                                   |
| 2: same, scatter                    | columns, sequential again | scratch (keys + carried), sequential by bucket |
| 3: insert                           | scratch, sequential       | table, local spans                             |

Cost: two extra sequential streams over the build columns (~24 MB each) plus ~9 MB of
scratch writes; benefit: up to 30 ms of misses removed. That is the design the numbers
support -- not the indirection.

## Decision log

| Date       | Decision                                                                                                                                                           |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-17 | Keep `radix_build` + `build_order` in the tree as the measured rejection (it is exact and costs 6 lines of IR), and record the mechanism it fails on.              |
| 2026-12-17 | Report the ordering cost separately (`radix_order_ns`): a permutation we did not pay for would have flattered the comparison.                                      |
| 2026-12-17 | Next: the three-pass scatter, which must carry the predicate result (bitmask) from pass 1 to pass 2 -- re-evaluating it is how the extra work would eat the 30 ms. |
