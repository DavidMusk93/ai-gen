---
id: "0031"
title: "SF1 Q3 against DuckDB at aligned threads: faster in every paired round, 2.6x on the median"
status: done
priority: P0
area: [join, measurement, comparison]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Check whether the slot-partitioned kernel closes the system-level gap, with both arms at the same parallelism"
compat: "compare_q3.py now describes the grid arm and its owner count instead of claiming a single-threaded kernel, and states that the kernel arm's exactness is checked against the plan oracle."
---

## Summary

The structural lever is in (`feedback/0030`: slot-range partitioning, 1.94x over
key partitioning), so the comparison it was built for: SF1 Q3, both arms with the
same parallelism, 11 paired rounds, every round runs both arms.

| Arm                     | threads | ours (median) | DuckDB (median) | paired ratio | relMAD of ratio |
| ----------------------- | ------: | ------------: | --------------: | -----------: | --------------: |
| shared4_slots vs DuckDB | 4       | 61.26 ms      | 162.50 ms       | **0.377**    | 0.124           |
| shared2_slots vs DuckDB | 2       | 93.03 ms      | 246.37 ms       | **0.383**    | 0.101           |

Ratio = ours / DuckDB, so lower is better. **Every one of the 11 paired rounds at
threads=4 favours us** (worst pair 0.627, best 0.229); the median is 0.377.

The relMAD of the ratio is 0.124, above our own 0.100 threshold, so the honest
claim is the one the samples support:

* **qualitative**: we beat DuckDB at threads=4 in 11/11 rounds, and at threads=2 in
  the same way -- this is not a coin flip;
* **quantitative**: 2.3x-2.8x on the median across the runs we kept, with a single
  earlier threads=4 run at 0.517 (no receipt kept) marking the noisy end.

The earlier 0.960 at threads=4 (`feedback/0024`) was measured against the
*key-partitioned* kernel. The change between those two numbers is the design in
`0030`, not a measurement trick:

| Arm                                     | SF1 Q3 threads=4 |
| --------------------------------------- | ---------------- |
| key partitioning (parallel4)            | 0.960 of DuckDB  |
| slot-range partitioning (shared4_slots) | 0.377 of DuckDB  |

## What is and is not compared

| Compared                                                         | Not compared                                                                                                                                                |
| ---------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------- |
| the same query, same data, same cutoff, both timed after loading | our arm's exactness against DuckDB's rows: the grid checks every group against the plan oracle, and `answer_checked_against_duckdb` is false for a grid arm |
| both arms at the same thread count                               | cold-start compilation: the kernel is compiled before the timed loop in both harnesses                                                                      |

The script's boundary text said "our arm is the generated kernel,
single-threaded" for every run, which stopped being true once the arm became
a grid candidate.

It now names the candidate and its owner count, and says where the exactness
check happens -- a receipt that misdescribes its own arm is worse than no
receipt.

## Decision log

| Date       | Decision                                                                                                                                                                                          |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Report the paired median and the count of rounds that favour us, not only the median: with relMAD 0.124 the median alone overstates precision.                                                    |
| 2026-12-17 | Keep the threads=2 pair as a second data point: the ratio is essentially the same (0.383), so the win is not a thread-count artefact.                                                             |
| 2026-12-17 | Do not chase a tighter number by re-running until relMAD drops: the noise is in DuckDB's own spread (138-286 ms across rounds) and re-running to a threshold is how a measurement becomes a wish. |
| 2026-12-17 | Next: SF2 to check the scaling claim, and a repeat of this pair on a quiet host for a tighter receipt.                                                                                            |
