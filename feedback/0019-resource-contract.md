---
id: "0019"
title: "The harness now carries a resource contract, and the single-table comparison is paired"
status: done
priority: P0
area: [measurement, harness]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Make a receipt self-describing about the machine and the engine, and refuse to measure on a host that cannot hold the run"
compat: "aigen_autobench gains --threads/--allow-busy, host and engine_config blocks in the receipt, and a refusal path; compare_duckdb.py gains paired alternating rounds."
---

## Summary

Two gaps closed:

1. **auto-bench enforces a resource contract.** Before preparing a single candidate
   it reads the machine (`nproc`, `/proc/meminfo`, `/proc/loadavg`, CPU model),
   estimates the working set, and refuses the run when the machine cannot hold it
   or is already busy. Every receipt now carries a `host` block and an
   `engine_config` block.
2. **The single-table cross-engine comparison is paired.** `compare_duckdb.py` now
   alternates the two arms inside one loop, like the join script, because unpaired
   medians measured the same DuckDB query at 240 and 596 ms on this host.

## The refusal path, and why it exists

| Condition                             | Behaviour                                            |
| ------------------------------------- | ---------------------------------------------------- |
| `MemAvailable` < 1.5x the working set | refuse, exit 2, print both numbers                   |
| `load1` > half the cores              | refuse, exit 2, unless `--allow-busy` is passed      |
| declared `threads` outside 1..cores   | refuse: a receipt must state the parallelism it used |

The join bench died in swap once (feedback/0012) and produced a 2x spread across
runs (feedback/0016). Both were the machine, not the kernel, and both are now a
check instead of a lesson.

## Paired single-table comparison, SF1 Q1

| Configuration                  | ai-gen kernel | DuckDB 1.1.3 | speedup    |
| ------------------------------ | ------------: | -----------: | ---------: |
| `threads=1` (aligned per core) | 56.2 ms       | 688.6 ms     | **12.25x** |
| `threads=4` (DuckDB default)   | 57.6 ms       | 185.7 ms     | 3.23x      |

Paired, both arms in the same loop, 7 rounds each, zero mismatches.

The 1-thread number is higher than the join's because this query groups by
two VARCHAR columns, which DuckDB does single-threaded with a hash table
while the kernel groups by a compile-time index.

## Receipt shape

```text
{
  "host":          {"cpu": ..., "cores": 4, "mem_available_bytes": ...,
                    "load1": 0.86, "working_set_bytes": ...},
  "engine_config": {"threads": 1, "opt_levels": "2,3",
                    "runtime_filter": false, "prefetch_distance": 0},
  "protocol":      {"rounds": ..., "margin_percent": ..., "max_relative_mad": ...,
                    "pairing": "forward/reverse alternating rounds"},
  "candidates":    [ ... every sample, every rejection ... ],
  "per_plan":      [ ... one decision per query shape ... ]
}
```

A number without `host` and `engine_config` is not a result; a reader cannot tell
whether the two arms ran on the same machine or with the same parallelism.

## Decision log

| Date       | Decision                                                                                                                                 |
| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | The contract is enforced in the tool, not documented in a note: a rule a run can ignore is a suggestion.                                 |
| 2026-12-17 | `--allow-busy` exists so a deliberately noisy run can be recorded, but its receipt says `load1` and the decision is not a winner.        |
| 2026-12-17 | Pairing moved into `compare_duckdb.py` as well; two scripts that measure differently would produce two kinds of number.                  |
| 2026-12-17 | Working set is estimated from the dataset size plus a factor, not measured: it is a guard against the swap death, not a memory profiler. |
