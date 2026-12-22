---
id: "0051"
title: "Predeclare one-percent late-stage margins; compact batch eight still loses"
status: done
priority: P0
area: [join, probe, measurement, tools]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Allow repeatable late-stage gains below the former three-percent gate"
compat: "Existing receipts keep their margin; legacy receipts default to three percent."
---

## Summary

Timing correction: 0052 found early shared-table clearing in timed fused
arms. The historical numbers below are preserved and cannot support
correct-query performance claims.

Model and clear-disabled exactness evidence is separate. Use 0053 for
requalified counts and DuckDB comparisons; buffer/b8 timings need
correct-protocol remeasurement.

The user lowered the late-stage requirement because a repeatable 1%
improvement can be valuable after larger gains are exhausted. New runs set
`JOIN_GRID_MARGIN=1` before measurement.

The grid records that margin; `auto_plan.py` reads it by default. An
explicit CLI override is recorded in the planner output, and missing
historical metadata defaults to 3%.

Exactness, quiet-host qualification, relMAD <= 0.10, chronological pairs and
one-variable candidates remain required. Pair ratios and bootstrap intervals
are descriptive supporting evidence; the planner remains the decision owner.

The compact-count batch-eight arm changes only probe batch width, holding
counts32, low hash, compact sums, fused clear, capacity and workers fixed.

| Scale | Scalar ms | Batch eight ms | Batch overhead |
| ----- | --------- | -------------- | -------------- |
| SF1   | 25.026    | 25.663         | 2.55%          |
| SF2   | 50.460    | 51.512         | 2.08%          |

Both 21-pair runs are exact and stable, with load1 3.15..3.46 on 128 logical
CPUs. `auto_plan.py` resolves scalar counts32 at both scales under the
predeclared 1% gate; both candidates remain within the 10% keep band.

The threshold change does not justify promoting a slower candidate.

## Code targets

| Target                  | Change                                                         |
| ----------------------- | -------------------------------------------------------------- |
| src/aigen_join_grid.c   | Validate and record requested margin; counts32 b8 arm          |
| scripts/auto_plan.py    | Consume receipt margin and stamp the effective value           |
| tests/test_auto_plan.py | 1.5% gain resolves at 1%, not 3%; overrides and invalid inputs |
| Makefile                | Run planner contract tests with comparison gates               |

## Verification gates

The actual CLI regression verifies a 1.5% measured gain, historical
defaults, an explicit 3% override and invalid/nonfinite margin refusal.
Existing compact scalar/b8 kernel and policy gates still pass.

Each grid checks all groups against the C oracle before timing. Code,
Markdown and public-tree lint gate the commit. No historical measurements or
policy calibration are rewritten.

## Decision log

1. Make the predeclared receipt margin the default planner authority.
2. Keep scalar counts32; retain negative buffer and batch evidence.
3. Continue with a phase-specific fixed-cost investigation, with formal scope
   and mutation before modifying the JIT phase boundary.
