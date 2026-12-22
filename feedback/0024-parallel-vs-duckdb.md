---
id: "0024"
title: "Matched parallelism on rn: the generated parallel join is ~2.4x faster than DuckDB"
status: done
priority: P1
area: [join, measurement, harness]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Produce the mirrored comparison the thread exists for, with the engine configuration stated on both sides"
compat: "compare_q3.py can measure a verified grid candidate (--kernel-candidate); the unverified partitioned bench arm is deleted."
---

## Summary

The mirrored comparison, on `rn` (3 cores, quiet), SF1 (1.5M orders x 6M items),
paired rounds, DuckDB configured through `--threads`:

| Our arm                                  | DuckDB                     | kernel   | DuckDB   | ratio     |
| ---------------------------------------- | -------------------------- | -------: | -------: | --------: |
| 2 partitions                             | 2 threads                  | 129.9 ms | 349.5 ms | **0.372** |
| 4 partitions (oversubscribed on 3 cores) | 3 threads (DuckDB default) | 93.4 ms  | 252.6 ms | **0.370** |

Earlier runs of the same configurations on the same host: 0.418 and 0.491. The
ratios sit between 0.37 and 0.49 across sessions, so the claim is "about 2x to
2.7x ahead at matched parallelism", not a single number.

The single-partition baseline on rn was 146.5 ms, so parallelism alone buys 1.6x
(146.5 -> 93.4 with 4 partitions on 3 cores); the rest of the advantage over
DuckDB is the per-core kernel, which was already 2.4x ahead at one thread.

## What this does and does not prove

| Proven                                                                     | Boundary                                                                                                                                             |
| -------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------- |
| at matched thread counts, the kernel is faster on this host and this query | one host, one query shape, one data set                                                                                                              |
| the parallel arm reproduces the reference exactly (grid gate)              | the grid compares against the reference, not against DuckDB, so the cross-engine check for the parallel arm is by transitivity through the reference |
| 2 partitions beat 4 on 3 cores (feedback/0023)                             | 4 partitions still beat 1 by 1.57x                                                                                                                   |

The comparison script records `answer_checked_against_duckdb: false` for the grid
arm rather than pretending otherwise; the single-partition arm remains the one whose
answer is compared key by key with DuckDB.

## The harness change that made it possible

The bench's own partitioned arm never worked (72,620 mismatched groups at
SF0.1, no return at SF1) and has been **deleted**.

`compare_q3.py --kernel-candidate parallel2` drives the verified grid
instead: one grid round per pairing step, median over the paired rounds,
exactness from the grid's own comparison to the reference.

## Decision log

| Date       | Decision                                                                                                                                                                |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Delete the second partitioned implementation instead of fixing it: two code paths for one measurement is how a number stops meaning anything.                           |
| 2026-12-17 | Report the range (0.37-0.49), not the best ratio; rn is stable but not a lab.                                                                                           |
| 2026-12-17 | Keep the single-partition arm as the cross-engine exactness check, and mark the parallel arm's answer check as skipped-by-design in the receipt.                        |
| 2026-12-17 | Next structural step is vector-probe (batching), which the cost split still points at; parallelism is now measured, so the next round can compare 2p+vector against 2p. |
