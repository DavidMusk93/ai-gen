---
id: "0050"
title: "Single-pass key buffers are exact but slower than compact scalar build"
status: done
priority: P0
area: [join, build, measurement, formal]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Reduce build locality cost with bounded fused per-bucket key buffers"
compat: "Opt-in buffered_build; existing build path and policy retain their contracts."
---

## Summary

Timing correction: 0052 found early shared-table clearing in timed fused
arms. The historical numbers below are preserved and cannot support
correct-query performance claims.

Model and clear-disabled exactness evidence is separate. Use 0053 for
requalified counts and DuckDB comparisons; buffer/b8 timings need
correct-protocol remeasurement.

The new JIT path scans the build once per slot-range owner, filters before
buffering, and drains 16 buckets of eight keys plus original rows. It has no
upfront full scatter and no native-wrapper compiler difference.

Both full and tail drains use the same insert chain; carried columns use the
stored row.

Fresh measurements predeclare the user's late-stage **1%** margin. Every
grid contains 21 alternating pairs on the same four physical cores.

`auto_plan.py` keeps scalar counts32 at both scales and retains buffers
within the 10% band. No performance candidate is advanced from this
experiment.

| Scale | Scalar counts32 ms | Buffered ms | Buffer overhead |
| ----- | ------------------ | ----------- | --------------- |
| SF1   | 25.085             | 25.904      | 3.27%           |
| SF2   | 50.614             | 52.339      | 3.41%           |

Host load1 is 3.09..3.39 across 128 logical CPUs. Both arms are exact and
stable. The initial 3% experiment measured 24.968/25.974 ms at SF1 and
50.677/52.151 ms at SF2.

SF2 was unresolved at 2.91%; those receipts retain their original threshold
and status. They are not retroactively converted to 1% decisions.

Separate whole-process perf: cycles 8.507B -> 8.744B, instructions 11.659B
-> 12.115B, cache misses 34.537M -> 30.715M, branch misses 108.583M ->
113.160M. Loading, oracle, JIT and prepare are included.

Fewer misses do not establish a faster join; these counters cannot isolate
the build phase.

## Architecture / Flow

`docs/models/join-buffer` records the mechanism, five selected invariants,
scope, good/mutation/rerun evidence and exact source alignment.

A full buffer on the final row returns to the scanner before starting EOF
tails. An explicit `buffer.is.tail` flag prevents confusing those two drain
modes.

## Code targets

| Target                   | Change                                               |
| ------------------------ | ---------------------------------------------------- |
| include/aigen_join.h     | Opt-in bounded buffer flag                           |
| src/aigen_join.c         | Require plain slot-range ownership                   |
| src/aigen_join_codegen.c | JIT scan, append, shared drain and tail completion   |
| src/aigen_join_grid.c    | One-variable counts32 buffer arm                     |
| tests/test_join_kernel.c | Shuffled original rows, carried columns, tail replay |
| Makefile                 | Buffer gates for lane and executed ASAN/UBSAN        |

## Verification gates

Correct TLC exploration passes before code; skipping EOF tails fails
`TailComplete`; correct rerun and source alignment pass.

The same missing-tail shape in the real JIT fails four regression cases,
then the original kernel passes. This demonstrates an adequate regression,
not a preexisting production bug.

Native tests, physical lane, existing formal/policy checks, Fil-C and
executed ASAN/UBSAN pass. Code, Markdown and public-tree lint gate the
commit.

Public receipts include both initial and fresh grid/planner results, process
perf, and model runs; host/config and source/binary identity are retained.

## Decision log

1. Keep the buffer candidate and its negative numbers; retain scalar counts32.
2. Preserve historical 3% receipts and predeclare 1% for subsequent rounds.
3. Do not rerun DuckDB for a candidate that is not promoted. The counts32
   comparisons in 0049 remain the latest qualified engine comparison.
4. Inspect unused build-only group counting before introducing another
   structural change; establish its phase contract with a model first.
