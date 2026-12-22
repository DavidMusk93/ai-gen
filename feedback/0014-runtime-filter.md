---
id: "0014"
title: "Runtime filter (bloom join filter) measured and rejected: it costs the cache miss it was meant to save"
status: done
priority: P2
area: [join, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Test the one lever the join cost split pointed at, at two bitmap sizes, and keep it only if the numbers say so"
compat: "Adds a runtime filter (bloom over build keys) to the join io and both arms; default off after measurement."
---

## Summary

feedback/0013 said probe is two thirds of the join and that unsuccessful
lookups walk 4.7 slots at a load factor of 0.69.

The classical answer is a runtime filter: build a bloom filter over the
build keys and let a probe row that cannot match stop after two bit tests.
It is implemented in both arms and measured at two bitmap sizes.

**It loses.**

| Scale | Bitmap   | filter on | filter off | filtered rows | verdict          |
| ----- | -------: | --------: | ---------: | ------------: | ---------------- |
| SF0.1 | 1 MiB    | 12.4 ms   | 10.9 ms    | 51.5%         | **+14% slower**  |
| SF1   | 1 MiB    | 128.5 ms  | 126.1 ms   | 51.1%         | **+1.9% slower** |
| SF1   | 0.25 MiB | 155.0 ms  | 144.2 ms   | 39.5%         | **+7.5% slower** |

The filter does exactly what it is supposed to: it rejects 51% of probe rows
before the table is touched. It still costs more than it saves.

## Why, and why this is the same lesson as block pruning

| Cost removed                                                                                         | Cost added                                                |
| ---------------------------------------------------------------------------------------------------- | --------------------------------------------------------- |
| a table probe whose chain is already ~1 step after multiply-shift (0.04 steps at SF0.1, 1.36 at SF1) | two random accesses into a bitmap that does not fit in L1 |

The filter trades one cheap cache miss (a small table entry) for two bitmap
accesses plus the build-phase writes.

It pays only when the per-probe cost is much larger than a bitmap hit -- a
bigger table, wider rows, or a chain measured in the plural. On this data at
this capacity it is not.

This is the same shape as feedback/0009 (block pruning): an optimisation
that adds memory traffic loses when the thing it removes is not the binding
constraint.

Both were predicted by their own diagnostic and both were still worth
measuring, because "not the binding constraint" is a claim about this data,
not a law.

## What stays

| Piece                             | Why keep it                                                                          |
| --------------------------------- | ------------------------------------------------------------------------------------ |
| the runtime filter implementation | the trade flips with table size; the next plan can enable it with `--runtime-filter` |
| the bitmap-size flag              | the two sizes above are the evidence that the parameter matters                      |
| `runtime_filtered` in the stats   | a rejected optimisation still tells the next round how much work it was aimed at     |

Default is **off**, and the reason is in the code where the flag is set, so a later
reader does not re-enable it by accident.

## Verification gates

| Gate                                              | Proves                                                                                                                                                                         |
| ------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| exactness                                         | 0 mismatched groups with the filter on at both scales (the first version had a shift bug that made the filter reject keys it had inserted; the gate caught 5,654 wrong groups) |
| `make test` / `make test-lane` / `make test-filc` | join validation and reference, both toolchains                                                                                                                                 |

## Decision log

| Date       | Decision                                                                                                                                                                                                             |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Implement the filter in the **reference** first and let the reference count filtered rows: the number that decides the question is "how many rows could this have avoided", not "did the kernel compile".            |
| 2026-12-17 | Measure two bitmap sizes instead of one: a single size cannot distinguish "bloom filters do not work here" from "this bitmap is the wrong size for this cache".                                                      |
| 2026-12-17 | Default off, with the measurement recorded next to the flag.                                                                                                                                                         |
| 2026-12-17 | The bloom shift bug (right shift instead of left) is worth remembering: a filter that rejects keys it inserted produces *wrong results*, not slow ones, so exactness must gate the filter as strictly as the kernel. |
