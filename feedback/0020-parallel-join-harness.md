---
id: "0020"
title: "Parallel join harness: one module, N partitions, N threads -- and no verdict yet on this host"
status: in-progress
priority: P0
area: [join, harness, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Run the partitioned join in threads, keep exactness, and let the grid decide instead of assuming parallelism pays"
compat: "The join grid gains parallel candidates, JOIN_GRID_ONLY and JOIN_SERIAL diagnostics; the kernel already partitioned by key."
---

## Summary

The structural candidate is now measurable: the grid compiles one module per
candidate, gives each partition its own table slice, runs a thread per partition,
joins them, and compares the merged result with the reference.

| Candidate (SF0.1, 9 rounds, all stable) | median       | relMAD | verdict           |
| --------------------------------------- | -----------: | -----: | ----------------- |
| baseline                                | **11.74 ms** | 0.067  | carried           |
| parallel2                               | 18.43 ms     | 0.053  | +57%, dropped     |
| parallel4                               | 15.06 ms     | 0.032  | +28%, dropped     |
| filter                                  | 13.79 ms     | 0.043  | +17%, dropped     |
| parallel4+filter                        | 16.07 ms     | 0.054  | +37%, dropped     |
| prefetch2                               | 14.81 ms     | 0.139  | unstable, retried |

At SF0.1 the work is a 12 ms kernel and thread start-up plus the duplicated row
scan cost more than the cores save: **parallelism loses where the job is small**,
which is what a plan-driven generator should be able to say.

At SF1 the picture inverts but is not yet a decision:

| Candidate (SF1, narrowed to two to fit memory) | median    | relMAD    | status         |
| ---------------------------------------------- | --------: | --------: | -------------- |
| baseline                                       | 149.51 ms | 0.032     | stable         |
| parallel4                                      | 125.86 ms | **0.280** | **no verdict** |

parallel4 is ~1.19x faster than baseline on the quiet part of the run, but
relMAD 0.28 means the numbers cannot be ranked.

A 4-core box that is also running other services will not show clean 4x
scaling, and this harness refuses to pretend it does.

## The bug worth remembering

The first parallel grid run crashed inside JIT code at a low address
(0x4cda2). ASan cannot instrument generated code, so the report said only
"unknown module".

The cause: `aigen_join_grid` set `io->runtime_filter` but never `io->bloom`,
so the runtime filter dereferenced a null bitmap.

`JOIN_SERIAL=1` (run the partitions one after another) isolated partitioning
from threading in one run, which is now a permanent diagnostic.

## Harness additions

| Addition                                                | Purpose                                                                       |
| ------------------------------------------------------- | ----------------------------------------------------------------------------- |
| `parallel2`, `parallel4`, `parallel4+filter` candidates | the structural lever, measured like any other                                 |
| `JOIN_GRID_ONLY=name,name`                              | narrow the set: six candidates x 52 MB is what pushes this host into swap     |
| `JOIN_SERIAL=1`                                         | run partitions serially to separate partitioning bugs from threading bugs     |
| per-partition table slices                              | total footprint unchanged by partitioning, so the comparison is about threads |

## Decision log

| Date       | Decision                                                                                                                                                                                                              |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Partitioning is data (key mask), not a second kernel: one compiled module serves every partition through the io's partition index.                                                                                    |
| 2026-12-17 | Plan capacity is divided by the partition count before compiling, because the generated mask must match the slice, not the whole table. Getting that wrong writes past a slice and only shows up as a JIT-side crash. |
| 2026-12-17 | The SF1 parallel number is recorded as unstable, not as a win. The machine currently has ~0.8 GB free and other services running; a verdict needs a quiet host or the memory headroom the resource contract asks for. |
| 2026-12-17 | Next: rerun baseline vs parallel4 at SF1 with 21 rounds on a quiet host; if parallel4 holds, compare it against DuckDB at 4 threads -- that is the comparison the whole thread exists for.                            |
