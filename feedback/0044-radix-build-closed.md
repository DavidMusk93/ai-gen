---
id: "0044"
title: "The radix build closes here: the scatter costs as much as the misses it removes, on this host"
status: done
priority: P1
area: [join, build, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Decide whether the in-kernel three-pass scatter is worth writing, with the scatter's steady-state cost measured rather than estimated"
compat: "The bench refills the bucketed build side twice and reports the median refill as partition_ns, so page faults cannot be blamed for the scatter's cost."
---

## Summary

`feedback/0043` left one question open: the scatter's 36-39 ms included the page faults
for ~24 MB of fresh scratch, so a version that reuses buffers might be cheap enough to
pay. It is not.

| SF1, 3 runs, repeats=3, all exact (`mismatched_groups: 0`)              | value                     |
| ----------------------------------------------------------------------- | ------------------------: |
| plain build phase                                                       | 48.27 / 105.17 / 68.41 ms |
| bucketed build phase                                                    | 40.39 / 41.26 / 42.86 ms  |
| scatter, **steady state** (median of two refills into the same buffers) | 46.48 / 44.96 / 72.17 ms  |

The refill is not cheaper than the first fill: the scratch is ~24 MB, larger than the
cache, so every refill re-reads the three source columns and re-writes three
destination columns from cold. Page faults were never the main cost.

| Comparison             | Numbers                                                                               |
| ---------------------- | ------------------------------------------------------------------------------------- |
| what bucketing saves   | build 48-105 ms -> 40-43 ms, i.e. ~5-60 ms but reliably ~10-30 ms                     |
| what the scatter costs | 45-72 ms per run                                                                      |
| net                    | **negative**, on a host whose memory system is the bottleneck (Xeon E5-2697 v2, DDR3) |

Both halves are real and both are now measured: bucketing helps the build, and paying
for it in a separate pass costs more than it saves *here*.

## Why a fused version is still plausible, and why it is not next

A single-pass version would not materialise three columns: it would insert
into per-bucket **key buffers** small enough to stay in L1/L2 (e.g.

4K keys per bucket, 64 buckets = 1 MB total), flushing a bucket when it
fills. That removes the 24 MB scratch and both extra streams; the cost
becomes the flush traffic only.

It is a real design, but it is a bigger change than the ones this session
validated end-to-end, and the measured margin it has to beat is ~10-30 ms of
build on a machine where a 48 MB scatter costs 45 ms.

Recorded as the next build experiment, not as a promise.

## What the build line leaves behind

| Finding                                                              | Receipt       |
| -------------------------------------------------------------------- | ------------- |
| 63% of the build phase is random-access cost                         | feedback/0041 |
| prefetch on the build costs +83% (miss is not on a dependency chain) | feedback/0040 |
| a permutation array trades random writes for random column reads     | feedback/0042 |
| bucketed input stabilises the build at ~42 ms                        | feedback/0043 |
| the scatter needed to produce it costs as much as it saves           | this file     |

That is a closed line with five measurements rather than one opinion, and the kernel
keeps the build as it is.

## Decision log

| Date       | Decision                                                                                                                                                                                           |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Fix the refill to recount buckets from zero: prefix-summing an already-summed array hands out positions past the scratch (it crashed the harness on the first attempt, which is how it was found). |
| 2026-12-17 | Measure the scatter's steady state specifically, so "reuse the buffers" could not be used to keep the idea alive without evidence.                                                                 |
| 2026-12-17 | Close the radix-build line: every step was measured, and the net is negative on this host.                                                                                                         |
| Date       | Next: the fused per-bucket key buffers (L1-resident, flush on fill), which is the only shape left that removes the 24 MB scratch entirely.                                                         |
