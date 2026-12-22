---
id: "0004"
title: "prefilter rejected, and the cost split that redirects the next candidate"
status: done
priority: P1
area: [codegen, plan, measurement]
created: 2026-12-16
updated: 2026-12-16
target_gain: "Close the prefilter gap with a measurement, and add a diagnostic plan that says which half of the kernel to attack next"
compat: "Adds AIGEN_STRATEGY_PREFILTER and AIGEN_PLAN_PROBE_SCAN; auto-bench marks diagnostic plans and never ranks them; auto-plan emits a cost_split."
---

## Summary

The gap auto-plan named in round 2 was `prefilter_twopass`: compact
surviving (rows, group) pairs into a stack buffer, then accumulate densely.

It was implemented, measured, and rejected -- but the round produced a more
valuable result than the candidate itself.

| Round                               | Candidates                                                            | Outcome                                                                               |
| ----------------------------------- | --------------------------------------------------------------------: | ------------------------------------------------------------------------------------- |
| r5 (SF0.1)                          | 14 = {q1, q1x, q1_noavg, probe_scan} x {scalar, prefilter} x {O2, O3} | `q1_noavg/scalar` 6.69 ms; prefilter 7.12-7.13 ms (+6%); `probe_scan` 2.45 ms         |
| plan r5                             | —                                                                     | cost split: scan+filter+group 4.04 ns/row, accumulation 7.84 ns/row (66% of the plan) |
| r6 (SF0.1, 15 rounds, 4 candidates) | q1_noavg scalar/prefilter                                             | **winner** `q1_noavg/scalar/O3` 6.53 ms, leading by 3.22%; prefilter 6.79-6.88 ms     |
| SF1 check                           | 4 candidates, 7 rounds                                                | same ordering: scalar 63.87-64.02 ms, prefilter 70.99 ms (+11%), probe 25.55 ms       |

## Why prefilter loses here

The filter keeps **98.6%** of Q1's rows. Compaction therefore copies almost every
row into a buffer and reads it back, while removing almost no work: the pass it
was meant to save (rows that should not be accumulated) is 1.4% of the input.

| Selectivity                 | What prefilter buys                 | What it costs                                              |
| --------------------------- | ----------------------------------- | ---------------------------------------------------------- |
| 98.6% (Q1)                  | saves accumulation on 1.4% of rows  | one extra write+read per surviving row, plus a second loop |
| low (a selective predicate) | saves a large share of accumulation | the same per-row traffic over far fewer rows               |

This is a **plan property, not a strategy property**: the strategy is correct and
will be reconsidered when a plan's predicate is selective. Recorded so the next
agent does not re-derive it.

## The cost split (the actual product of this round)

`probe_scan` is a diagnostic plan: the same scan, predicate and group index
as `q1_noavg`, with COUNT as the only aggregate.

Subtracting it from the full plan gives the cost of the accumulation side,
on the same host and the same data, without a profiler:

| Component                   | SF0.1       | SF1         |
| --------------------------- | ----------: | ----------: |
| scan + filter + group index | 4.04 ns/row | 4.26 ns/row |
| five sum accumulations      | 7.84 ns/row | 7.57 ns/row |
| share of accumulation       | 66%         | 64%         |

The next candidate is therefore on the accumulation side, not the scan side:
`pipelined_accumulators` (two alternating accumulator blocks, merged at the
end) targets the store-to-load forwarding chain that serialises

when consecutive rows share a group.

## A decision-quality fix this round forced

At first, `probe_scan` was ranked with the query plans. It is the fastest
candidate by construction -- it does one sixth of the work -- so the receipt
declared a "no winner" between two probe variants and ignored the real plans.

| Rule                              | Detail                                                                                      |
| --------------------------------- | ------------------------------------------------------------------------------------------- |
| Diagnostic plans are measured     | their numbers are the cost model's inputs                                                   |
| Diagnostic plans are never ranked | `aigen_plan_kind_is_diagnostic` marks them; eligibility is false by construction            |
| The receipt says so               | `"diagnostic": true` and `"diagnostic plan: measured, never ranked"` in the rejection field |
| auto-plan skips them              | neither kept, dropped nor retried; they only feed `cost_split`                              |

A harness that compares a smaller job to a bigger one and reports the smaller as
faster is worse than no harness, because it looks like evidence.

## Verification gates

| Gate                           | Proves                                                                          |
| ------------------------------ | ------------------------------------------------------------------------------- |
| `make test` / `make test-filc` | plan validation and result comparison still pass in both toolchains             |
| r5 exactness                   | prefilter produced the same digest as scalar on all three query plans           |
| r6 margin                      | with 15 rounds the winner clears the 3% margin; a 9-round run had not           |
| SF1 check                      | the ordering survives ten times the rows; the cost split is stable (66% vs 64%) |

## Decision log

| Date       | Decision                                                                                                                                                             |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-16 | Keep `prefilter` as a selectable strategy and document the selectivity condition under which it should win again, instead of deleting a measured-rejected candidate. |
| 2026-12-16 | Add a diagnostic plan kind rather than a profiler: the subtraction runs on the same data, in the same process shape, and its result is a number the plan can cite.   |
| 2026-12-16 | Make diagnostics ineligible inside the tool, not just in a comment, after the first receipt ranked one as the winner.                                                |
| 2026-12-16 | 15 rounds changed the decision from "no winner" (0.96% lead) to "winner" (3.22%): the margin gate and the round count interact, and the receipt records both.        |
| 2026-12-16 | Next gap: `pipelined_accumulators`, chosen from the cost split (accumulation is 64-66% of the plan) rather than from intuition about scanning.                       |
