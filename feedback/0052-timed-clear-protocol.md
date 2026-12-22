---
id: "0052"
title: "Verify the timed result before clearing the shared join table"
status: done
priority: P0
area: [join, measurement, correctness, formal]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Restore correct-query timing before further optimization"
compat: "Preserve explicit-clear ABI semantics and historical receipts; invalidate affected timing claims separately."
---

## Summary

The old grid enabled `clear_on_count` for every build and probe worker
during timed fused-clear rounds. Each generated count scans the entire
shared table.

Build therefore cleared the table before probe; the oracle prepass used
clear disabled and did not cover that timed protocol. An instrumented real
JIT replay at SF1 reports **zero timed probe matches**.

This is a benchmark correctness bug.

The repaired runner keeps clear disabled throughout build and probe, joins
both phases, then calls one count-only clear. The timer includes that final
clear.

An untimed preflight validates the full result, replays the timed protocol,
compares its pre-clear table digest, and verifies the clear count and empty
table.

`auto_plan.py` and `compare_q3.py` reject missing or failed timed protocol
verification. Compact gathering also copies only the actual aggregate count.

Historical raw receipts and their margins remain unchanged. The affected
grid arms and their derived DuckDB comparisons are no longer correct-query
timing evidence.

The correction manifest lists them; clear-disabled oracle, model and
real-kernel correctness evidence remains separate.

Buffer and b8 performance rejections from 0050/0051 need remeasurement under
the corrected protocol.

## Architecture / Flow

```text
graph: flat
[build with clear disabled] -> [join every builder]
                                         |
                                         v
                              [probe with clear disabled]
                                         |
                                         v
                               [join every probe]
                                         |
                         [preflight only: digest matches oracle pass]
                                         |
                                         v
                             [one count-only clear]
                                         |
                                         v
                              [empty table for next round]
```

## Code targets

| Target                       | Change                                                                            |
| ---------------------------- | --------------------------------------------------------------------------------- |
| src/aigen_join_grid.c        | Shared pipeline/clear ordering, digest replay, empty-table gate and failure exit  |
| scripts/auto_plan.py         | Refuse eligible join timings without verified timed protocol                      |
| scripts/compare_q3.py        | Refuse missing verification, inexact or zero timing; predeclare comparison margin |
| tests/test_auto_plan.py      | Historical missing and explicitly failed protocol receipts cannot advance         |
| tests/test_compare_q3.py     | Inexact, zero or unverified grid timings cannot be compared                       |
| docs/models/join-count-phase | ClearBarrier model, mutation, source alignment and actual JIT replay              |

## Verification gates

The correct finite barrier model passes before implementation. `EarlyClear`
violates `ClearAfterProbe`; the correct model reruns and aligns with final
source.

One initial mutation had an incompletely assigned variable and was
unverified; parenthesizing the assignment produced fresh completed evidence.

Actual early clear reintroduced into the repaired runner fails the digest
canary and exits 1. The unchanged correct runner passes. The original
zero-match replay is archived.

Native, Fil-C, lane, join ASAN/UBSAN, planner/comparison tests and legacy
policy consistency checks pass.

Policy checks still compare historical sizing/shape receipts; they do not
rehabilitate invalid fused timings or automatically select the new
experimental count-entry arm. No general policy expansion is claimed.

## Decision log

| Evidence                                                | Decision                                                                              |
| ------------------------------------------------------- | ------------------------------------------------------------------------------------- |
| Old timed SF1 probe matches = 0                         | Withdraw affected correct-query performance claims                                    |
| EarlyClear model and real-grid mutation fail            | Fix the clear barrier and verify the actual timed protocol                            |
| New replay digest and empty-table checks pass           | Measure new candidates only through the repaired runner                               |
| Prior counts32, buffer and b8 receipts used early clear | Requalify counts32; retain buffer/b8 code and history pending correct-protocol reruns |

The manifest is
`docs/receipts/join-clear-protocol-correction-2026-12-17.json`. New
calibrated timings and DuckDB comparisons are recorded in 0053.

Known concurrent cases, including repeated keys crossing probe windows and
legacy build-only foreign slot reads, remain explicit model limitations.
