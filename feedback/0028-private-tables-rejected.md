---
id: "0028"
title: "Private tables are exact but not faster: the duplicated build scan pays for the saved probe scan"
status: done
priority: P1
area: [join, parallelism, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Turn the split_scan diagnostic into a correct design and see whether the ~2x is real"
compat: "Kernel gains a start-at-window row scan (S4) and a no_key_partition mode; the gate covers private tables at 1/2/4 workers. The grid carries parallel2+private and parallel4+private."
---

## Summary

The split_scan diagnostic said a disjoint row window per worker is worth roughly
half of the parallel arm's time (`feedback/0027`). The correct version is now
implemented and gated -- and it is **not faster**:

| Candidate (SF1, cc) | rounds | median    | relMAD | verdict                  |
| ------------------- | -----: | --------: | -----: | ------------------------ |
| parallel2           | 9      | 105.21 ms | 0.049  | eligible                 |
| parallel2 + private | 9      | 128.43 ms | 0.088  | eligible, **22% slower** |
| parallel2           | 21     | 166.20 ms | 0.266  | host too noisy           |
| parallel2 + private | 21     | 177.05 ms | 0.191  | host too noisy           |

The two eligible rounds disagree on magnitude but not on order, and the
21-round runs cannot decide anything (both above the 0.100 relMAD
threshold).

Recorded as **indicative rejection**, not a margin-qualified one; the grid
still refuses to rank with `no-winner` when the host is this noisy.

## Why it loses: the build scan is duplicated too

```text
key partitioning (parallel2)          private tables (parallel2+private)
  build: worker p inserts half   -->    build: worker p inserts ALL 1.5M rows
  probe: worker p scans ALL 6M   -->    probe: worker p scans its 3M rows
         and drops other keys                 no drop, merge at the end
```

| Work                             | key partitioning | private tables        |
| -------------------------------- | ---------------- | --------------------- |
| build rows inserted (per worker) | 0.75M            | 1.5M                  |
| probe rows scanned (per worker)  | 6.0M             | 3.0M                  |
| post-pass                        | none             | merge 2 x 726k groups |

Build is 1.5M rows against a 6M probe, so duplicating the build costs more
than halving the probe saves at this ratio (measured phase split: build
54-60 ms, probe 91-99 ms single-threaded).

The private design moves work from the cheap side to the expensive side.

## The design this points at

```text
      phase 1: cooperative build (partitioned, no duplication)
      ------------------------------------------------------ barrier
      phase 2: probe over row ranges against ONE read-only table
```

A single shared table, built cooperatively, then a row-partitioned probe
over a read-only table removes both duplications.

It costs a barrier and requires the probe phase to be lock-free by
construction (read-only), which is exactly the kind of change that needs its
model entry (S4 extended: build partition vs probe partition are

independent choices) before its code.

## Decision log

| Date       | Decision                                                                                                                                                                                                                                         |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-17 | Start-at-window implemented and gated at 1/2/4 workers: a scan seeded with the window's first row tiles the input exactly once (S4), and exactness at 2 and 4 workers proves the windows are disjoint (identical full scans would double-count). |
| 2026-12-17 | Private tables kept in the grid as a measured candidate, not deleted: they are exact, and the reason they lose is a number (duplicated build), not a taste.                                                                                      |
| 2026-12-17 | No margin-qualified verdict on the 21-round runs: relMAD 0.19-0.27 on a host with load 1.7. The 9-round pair (relMAD 0.049/0.088) is reported as indicative.                                                                                     |
| 2026-12-17 | Next: shared-table two-phase design (cooperative build, barrier, row-partitioned probe), model first.                                                                                                                                            |
