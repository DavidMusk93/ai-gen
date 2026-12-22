---
id: "0018"
title: "Align the engine configuration first: per core we are 2.4x ahead, at DuckDB's default threads it is parity"
status: done
priority: P0
area: [measurement, join]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Stop comparing a single-threaded kernel with a parallel default, and report both alignments with a paired protocol"
compat: "compare_q3.py gains --threads/--memory-limit and paired cross-engine rounds; compare_duckdb.py gains --threads."
---

## Summary

Every cross-engine number in this repository compared a **single-threaded
kernel** with **DuckDB at its default configuration**, which on this host
means four threads. That measures the thread count, not the kernel.

With the configurations aligned:

TPC-H Q3 at SF1, paired rounds (each round runs both arms once, order alternating),
7 rounds, zero mismatches in both:

| Configuration                      | ai-gen kernel | DuckDB   | ai-gen / DuckDB                 |
| ---------------------------------- | ------------: | -------: | ------------------------------: |
| **threads = 1** (aligned per core) | 162.9 ms      | 391.9 ms | **0.416 -- we are 2.4x faster** |
| **threads = 4** (DuckDB's default) | 161.9 ms      | 168.6 ms | 0.960 -- parity                 |

TPC-H Q1 (`q1_noavg/vec4`) at SF1, medians per arm (this script is not paired yet):

| Configuration | ai-gen kernel | DuckDB   | speedup |
| ------------- | ------------: | -------: | ------: |
| threads = 1   | 61.1 ms       | 596.1 ms | 9.75x   |
| threads = 4   | 51.8 ms       | 176.3 ms | 3.40x   |

The join verdict changes completely: feedback/0012 recorded "we lose to
DuckDB by 1.155x at SF1" from a 1-thread kernel against a 4-thread engine.

Per core the kernel is ahead; the system-level gap is the parallelism, which
is exactly the structural lever feedback/0016 named.

## Why the Q1 numbers are less trustworthy, and what to do about it

The same DuckDB Q1 query at one thread measured 240 ms in an ad-hoc session
and 596 ms through the script.

The script still takes one median per arm from separate runs; the join
script now alternates both arms inside one loop precisely to remove that
difference.

**The single-table comparison needs the same treatment before its 1-thread
number is quoted.** Recorded here rather than quietly using the better
number.

## What "aligned" has to include

| Setting                    | Why it matters                                         | What we now do                                    |
| -------------------------- | ------------------------------------------------------ | ------------------------------------------------- |
| `threads`                  | a parallel default against a serial arm measures cores | explicit flag, default 1, echoed into the receipt |
| `memory_limit`             | too small a limit makes the engine spill and look slow | explicit, echoed into the receipt                 |
| `preserve_insertion_order` | changes how much sorting work the engine does          | explicit `false` on both sides                    |
| data location              | parquet decode is excluded from both arms              | both load into memory before timing               |

## Decision log

| Date       | Decision                                                                                                               |
| ---------- | ---------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Every cross-engine receipt carries the engine's configuration block. A ratio without `threads` is not a result.        |
| 2026-12-17 | Report both alignments: per-core (threads=1) and system (DuckDB's default). One alone answers a question nobody asked. |
| 2026-12-17 | Correct 0012's claim in the README rather than leaving a "we lose" line that a configuration mismatch produced.        |
| 2026-12-17 | The Q1 1-thread number stays marked as unpaired until compare_duckdb.py gets the same alternating loop.                |
