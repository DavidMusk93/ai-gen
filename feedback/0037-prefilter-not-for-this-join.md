---
id: "0037"
title: "The probe prefilter is not for this join: at a 49% pass rate compaction is a net byte loss"
status: done
priority: P1
area: [join, selectivity, decision]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Decide the last single-table lever (compaction) for the join with accounting, not with the Q6 precedent"
compat: "No feature added. The 'skip the predicate' diagnostic was built, measured, and removed: it cannot answer the question it was built for."
---

## Summary

`prefilter` won 41.7% on Q6 where the predicate kept **4.2%** of rows, and
lost on Q1 where it kept much more.

The join's probe predicate keeps **49%** (`l_shipdate > cutoff`), which is
the case the Q6 result does *not* cover. So: account for it.

Per probe row, today and with a compaction pass:

| Row kind           | today                                           | with a prefilter pass                                                                    |
| ------------------ | ----------------------------------------------- | ---------------------------------------------------------------------------------------- |
| filtered out (49%) | read `l_shipdate` (4 B), branch, skip the table | read `l_shipdate` (4 B), **store index (4 B), load index (4 B)**, gather, skip the table |
| passing (51%)      | read 4 B + probe the table                      | read 4 B + **store + load index (8 B)** + probe the table                                |

Compaction adds traffic to both classes and removes nothing: the 49% already
skip the table today because the branch skips them.

What it can still buy is the branch mispredict at a 49/51 ratio -- the worst
possible ratio for a predictor -- and that is the only quantity to weigh it
against.

The Q6 case was different in kind: at 4.2% pass, a row that survives is a *rare*
event, so compaction removes 96% of the downstream work rather than 0%.

## The instrument I built could not answer the question

`shared4_slots_nopred` (evaluate no predicate, every row reaches the table)
measured **93.05 ms against 57.47 ms** -- slower, because dropping the
predicate doubles the table probes.

The number therefore mixes the predicate's cost with 2x probe work and
bounds nothing.

| Instrument                    | What it actually measures                                                           |
| ----------------------------- | ----------------------------------------------------------------------------------- |
| depth-one (`feedback/0034`)   | the chain walk alone -- clean, because it removes exactly the walk                  |
| skip-predicate (this attempt) | predicate cost **plus** every extra probe -- not separable                          |
| `perf` branch-misses          | the quantity that matters here; `perf` is not installed and `perf_event_paranoid=3` |

The candidate and its flag were **removed** rather than left in the grid: an
instrument that cannot answer its own question is worse than no instrument, because
the next round would quote it.

## Decision

Do not build the probe prefilter. Recorded as a decision with the accounting, and
revisit only if a branch-miss counter becomes available (then the ceiling is
measurable and the decision can be made on a number).

## What this leaves

| Lever                             | Status                                                                                                                                                                     |
| --------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| probe micro-structure             | closed (batch, prefetch, chain walk, runtime filter)                                                                                                                       |
| probe layout                      | closed (sorted-predicate skip needs the wrong clustering)                                                                                                                  |
| probe compaction                  | closed here by accounting; needs a counter to reopen                                                                                                                       |
| **the harness's own table reset** | open: every round clears `capacity x stride` slots (88 MB at SF2) before timing, which is pure overhead we charge ourselves; an epoch-per-slot design removes those writes |
| build side                        | open: 54-60 ms of the single-threaded 150 ms, and the same accounting applies                                                                                              |

## Decision log

| Date       | Decision                                                                                                                          |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Decide by byte accounting plus the selectivity contrast with Q6, and say plainly that the mispredict term is unmeasured.          |
| 2026-12-17 | Remove the diagnostic that failed to isolate its quantity; keep depth-one, which did isolate its quantity.                        |
| 2026-12-17 | Next: epoch-based table reset, because the reset is inside our own timed region and costs a measurable number of bytes per round. |
