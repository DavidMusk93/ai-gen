---
id: "0034"
title: "The chain walk is 19% of the kernel, below what a wider probe vector would cost: vector_probe is not worth building"
status: done
priority: P1
area: [join, measurement, decision]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Decide vector_probe with a ceiling number instead of building a third probe-microstructure change"
compat: "Grid gains shared4_slots_d1: a diagnostic that keeps the slot load and the compare and drops the chain walk. Diagnostic only: results are wrong by construction."
---

## Summary

`scripts/auto_plan.py` keeps offering `vector_probe` (8-16 probe rows per
iteration with their slots resolved together).

Two earlier attempts in that family already lost -- `batch8` at +40%
(`feedback/0026`) and `prefetch` at scale-dependent `-7.5%..+10%`
(`feedback/0015`).

Before building a third, measure the ceiling: how much of the kernel is the
chain walk at all?

The diagnostic keeps everything except the walk: load the entry at the key's first
slot, compare it, and stop (hit or miss). Results are wrong by construction, so it is
never ranked.

| SF1, 15 rounds, cc (one machine state, paired) | median    | relMAD |
| ---------------------------------------------- | --------: | -----: |
| shared4_slots_compact (real)                   | 122.79 ms | 0.123  |
| shared4_slots_d1 (no chain walk)               | 99.28 ms  | 0.092  |
| **chain walk share**                           | **19.1%** |        |

With the probe at roughly two thirds of the kernel, the walk is **~12.6% of the
whole run** -- the absolute ceiling for any probe-microstructure change, and
`batch8` was already measured costing +40% to deliver it.

**Decision: do not build `vector_probe`.** The measured ceiling (12.6%) is below the
measured cost of the machinery that would collect it (40%).

## Why the absolute numbers moved

These two arms run in the same round and are paired, but the same candidate measured
65 ms two rounds earlier. The machine state is roughly 2x slower right now (another
session's load), so:

* the **ratio within the round** is used for the decision;
* the **absolute milliseconds are not** compared to any earlier receipt.

That is the rule the receipts carry anyway, and it is why this file makes no claim
about "the kernel is now 122 ms".

## What this closes and what it opens

Closed: the probe's microstructure. Prefetch, batching, runtime filter and now the
chain walk have all been measured against their own ceiling; the remaining levers are
not in the probe loop.

Open, in order of the evidence:

| Lever                           | Evidence it is where the time is                                                                                                      |
| ------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------- |
| scan bandwidth / column pruning | the probe streams the columns it needs; the join rate is 4.7% of rows, so most of the scan is spent on rows that die in the predicate |
| predicate evaluation order      | `l_shipdate > cutoff` keeps ~49%; block-level min/max over the date column could skip whole blocks                                    |
| SIMD predicate + compaction     | the one lever from the single-table work (`vec4`) not yet applied to the join's probe                                                 |

## Decision log

| Date       | Decision                                                                                                                                                      |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Build a diagnostic instead of the feature: the diagnostic costs one branch and one flag, the feature costs days.                                              |
| 2026-12-17 | Keep `shared4_slots_d1` in the grid as a diagnostic, marked wrong by construction and never ranked, so the ceiling can be re-measured after any probe change. |
| 2026-12-17 | Do not compare absolute times across machine states: the same binary measured 65 ms and 123 ms in different rounds.                                           |
| 2026-12-17 | Direction changes to the scan side: date-block pruning is the cheapest next candidate, and it fits the existing block/metadata machinery.                     |
