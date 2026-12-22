---
id: "0032"
title: "SF2: still ahead in every paired round, but the margin narrows from 2.6x to 2.0x"
status: done
priority: P0
area: [join, measurement, scaling]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Check whether the slot-partitioned win survives a 2x larger build and probe"
compat: "No code change: new SF2 datasets (orders regenerated), two receipts."
---

## Summary

The SF1 win (`feedback/0031`: 0.377 of DuckDB at threads=4) could have been a
cache artefact. It is not: at SF2 it holds, with a smaller margin.

| Scale   | rows (build / probe) | ours (median) | DuckDB (median) | ratio     | rounds we win | relMAD |
| ------- | -------------------- | ------------: | --------------: | --------: | ------------: | -----: |
| SF1     | 1.5M / 6.0M          | 61.26 ms      | 162.50 ms       | 0.377     | 11/11         | 0.124  |
| **SF2** | 3.0M / 12.0M         | 168.90 ms     | 280.20 ms       | **0.487** | **11/11**     | 0.262  |

All runs at threads=4 with the kernel arm as the `shared4_slots` grid candidate.
Ratio = ours / DuckDB.

## What the scaling says

| Arm    | SF1      | SF2      | growth            |
| ------ | -------: | -------: | ----------------: |
| ours   | 61.3 ms  | 168.9 ms | 2.76x for 2x data |
| DuckDB | 162.5 ms | 280.2 ms | 1.72x for 2x data |

Our arm grows faster than the data, DuckDB's does not. Two measured candidates for
that, both from this round:

1. **working set**: at SF2 our side streams 516 MB of lineitem while holding a
   2M-slot table (~109 MB) plus the passenger columns; the machine has ~2 GB
   available, so the probe scan is competing with its own table for cache and
   memory bandwidth;
2. **the grid is no longer quiet at SF2**: `parallel4` 173.86 ms (relMAD 0.169),
   `shared4_slots` 140.74 ms (relMAD 0.181), `shared2_slots` 215.44 ms (relMAD
   0.130) -- all above the 0.100 threshold, so the *design* comparison at SF2 is
   **unresolved**, while the paired DuckDB ratio still favours us 11/11.

That is the honest split: the win is structural and survives the 2x, the margin
does not survive the same way, and at SF2 the host cannot settle a design margin.

## Data note

The SF2 lineitem parquet that was already in `.tmp` was exported for a
different query shape and **has no `l_orderkey`** -- the join could not use
it.

SF2 was regenerated from `dbgen(sf=2)`: 11,997,996 lineitem rows, 3,000,000
orders, and the orders parquet now carries only the three columns this query
needs.

The stale file was removed rather than left to trap the next run (it did
trap this one: the bench answered
`dataset .tmp/li_sf2.aigen has no column l_orderkey`).

## Decision log

| Date       | Decision                                                                                                                                                            |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Report the SF2 design comparison as unresolved instead of quoting 140.74 vs 173.86: both relMAD above threshold.                                                    |
| 2026-12-17 | Treat 11/11 paired wins as the claim that survives noise, and the 0.487 median as indicative -- same rule as SF1.                                                   |
| 2026-12-17 | Next: shrink our SF2 working set (passenger columns are carried per group; probe only what the aggregate needs) and re-check whether our growth returns to ~linear. |
