---
id: "0027"
title: "The duplicated scan is about half of the parallel join's time -- quantified before building the fix"
status: done
priority: P1
area: [join, measurement, verification]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Decide whether a plan-level scan split is worth building, with a number instead of an intuition"
compat: "Adds a diagnostic `row_begin`/`row_end` scan window to the join io and the `split_scan` grid candidate (never ranked). A private-table candidate was written, failed exactness, and was removed."
---

## Summary

Key partitioning makes every worker scan **all** probe rows and throw away
the ones it does not own.

A diagnostic measures that duplication directly: the same kernel with a
disjoint `[row_begin, row_end)` window per worker, which covers every row
exactly once but produces wrong results by construction.

| Candidate (SF1, 21 rounds, cc; host noisy, relMAD in the table) | median       | relMAD |
| --------------------------------------------------------------- | -----------: | -----: |
| parallel2 (each worker scans all rows)                          | 136.06 ms    | 0.149  |
| parallel2 + split_scan (disjoint window, wrong answer)          | **91.60 ms** | 0.206  |
| parallel4                                                       | 111.11 ms    | 0.263  |
| parallel4 + split_scan                                          | **61.34 ms** | 0.230  |

An earlier, quieter run of the same pair: parallel2 177.63 ms vs split_scan
91.60 ms. Both runs put the duplication at **roughly half** of the parallel arm's
time, and the direction is stable across two rounds and two host states.

The absolute numbers in this round are noisy (relMAD 0.15-0.26); the diagnostic is
recorded as indicative, and nothing was promoted on the strength of it.

## What this justifies, and what it does not

| Justified                                                                                            | Not justified                                                                                                                                                  |
| ---------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| a plan-level split of the probe input is the next lever: it removes ~half of the parallel arm's time | that a private-table design will *realise* that gain: the merge, the extra memory (P tables) and the loss of the closed-domain key locality all cost something |

The private-table candidate was implemented (one full table per worker,
row-range scan, merge by key) and **failed exactness** (28,360-42,780 groups
disagreed with the reference), so it is **not in the grid**.

It has no gate yet, and an unverified candidate in a grid is exactly what
feedback/0023 removed once already.

## Decision log

| Date       | Decision                                                                                                                                                                                                  |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Quantify with a wrong-by-construction diagnostic before building the correct version: the diagnostic is cheap and its answer decides whether the feature is worth a gate.                                 |
| 2026-12-17 | Remove the private-table candidate from the grid until it has a kernel gate covering parallel workers with row ranges and a merge. Same rule as the bench arm: an unverified path does not ship a number. |
| 2026-12-17 | Record the diagnostic despite host noise, with relMAD, and mark it indicative. The direction (duplication ~ half) survived two rounds; the magnitudes did not.                                            |
| 2026-12-17 | Next: gate the private-table design in the kernel gate (2 workers, disjoint row windows, merge, exactness against the reference), then measure it against `parallel2`.                                    |

## Addendum: the first implementation attempt, and what the model now says

The private-table design (one full table per worker, disjoint row window,
merge by key) was implemented and **failed its own gate at four workers**:
two workers were exact, four disagreed, and the debug counters showed

workers 1..3 accumulating nothing. The cause is a single design error, now
encoded as invariant **S4**:

| Design                    | Window                                                 | What happens                                                                               |
| ------------------------- | ------------------------------------------------------ | ------------------------------------------------------------------------------------------ |
| head-start (what I wrote) | scan starts at row 0, body skips rows below the window | a worker whose window begins past row 0 exits on its first compare and contributes nothing |
| start-at-window           | scan starts at the window's first row                  | the union of the workers' windows tiles the input exactly once                             |

The model enumerates both and reports the head-start variant as a defect
(`S4-head-start`), so the next implementation starts from a checked design
instead of from a guess.

The uncommitted attempt was reverted; the tree is green again and the grid
still contains only verified candidates.

**Rule restated**: an optimisation that changes *which rows a worker sees*
is a state-machine change, and it needs its model entry before its code.

The split_scan diagnostic (S4's motivation) remains in the grid, wrong by
construction and never ranked.
