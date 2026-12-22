---
id: "0053"
title: "Hoist count phase selection and retain repeatable late-stage gains"
status: done
priority: P0
area: [join, codegen, measurement, formal]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Resolve repeatable improvements at the predeclared one-percent margin"
compat: "Default groups_seen and explicit clear remain unchanged; split callers opt in to build-only deferral."
---

## Summary

Build-only group counts are discarded by the split grid. Deferring them with
a phase check inside each count iteration is exact but slower.

Moving that check to the count entry avoids both unnecessary build reads and
per-slot flag work.

Each measurement below changes one variable, uses 21 alternating pairs on
the same four physical cores, and predeclares **1%**.

All timed protocols pass 0052's preflight and all arms pass exactness, quiet
observations and relMAD <= 0.10.

| Variable / scale               | Control ms | Candidate ms | Median reduction | Paired ratio | Candidate wins |
| ------------------------------ | ---------- | ------------ | ---------------- | ------------ | -------------- |
| Per-slot deferral / SF1        | 28.231     | 29.743       | -5.36%           | 1.0552       | 1/21           |
| Per-slot deferral / SF2        | 56.726     | 59.679       | -5.21%           | 1.0491       | 1/21           |
| Entry deferral / SF1           | 28.340     | 27.677       | 2.34%            | 0.9753       | 21/21          |
| Entry deferral / SF2           | 56.831     | 55.665       | 2.05%            | 0.9827       | 20/21          |
| counts32 requalification / SF1 | 29.056     | 28.555       | 1.73%            | 0.9820       | 20/21          |
| counts32 requalification / SF2 | 58.173     | 56.823       | 2.32%            | 0.9762       | 21/21          |

`auto_plan.py` resolves entry deferral and narrow counts in both scales, and
keeps the slower per-slot shape as a negative candidate.

The entry paired median 95% bootstrap intervals are [0.97375, 0.97996] and
[0.97902, 0.98402]. These are descriptive supporting evidence; the planner
owns advancement.

Counts32's correct-protocol benefit is smaller than 0049's invalid timing
claim.

Latest installed DuckDB **2.0.1** comparisons use 11 alternating pairs per
scale/thread setting. Both engines use matching worker counts and the same
affinity. New comparison receipts explicitly predeclare 1% and remain stable.

| Scale / threads | ai-gen ms | DuckDB ms | Median paired ratio | ai-gen wins |
| --------------- | --------- | --------- | ------------------- | ----------- |
| SF1 / 2         | 40.105    | 47.157    | 0.8470              | 11/11       |
| SF2 / 2         | 80.510    | 95.634    | 0.8388              | 11/11       |
| SF1 / 4         | 27.521    | 32.681    | 0.8499              | 11/11       |
| SF2 / 4         | 55.276    | 57.305    | 0.9636              | 10/11       |

These are the two-table Q3 join/aggregation shape, without the customer
predicate. File parsing is excluded on both sides; ai-gen includes its final
clear.

Every ai-gen group is checked against the C oracle, and the actual timed
protocol passes the pre-clear digest canary. Parallel top-10 is not
separately checked against DuckDB.

The result is a bounded join comparison, not full TPC-H.

## Architecture / Flow

```text
graph: flat
[build and no probe and no clear request] -- opt-in --> [groups_seen = 0, no count reads]
                          |
                        otherwise
                          |
                          v
               [count all occupied slots]
                          |
                          v
           [honor explicit clear and report count]
```

Plan value 1 checks the same stable predicate in the loop; value 2 checks once
before entering it. Count-only, full and probe calls keep counting. An explicit
clear overrides deferral. The default plan retains legacy build-only counts.

## Code targets

| Target                   | Change                                                                             |
| ------------------------ | ---------------------------------------------------------------------------------- |
| include/aigen_join.h     | Opt-in build-only count contract; retain rejected loop and new entry shapes        |
| src/aigen_join_codegen.c | No table reads on deferred calls; one entry branch before count PHIs               |
| src/aigen_join_grid.c    | Explicit 2/4-worker entry arms; retained per-slot arm; corrected clear protocol    |
| tests/test_join_kernel.c | Phase counts, count-only, full calls, explicit clear and no-buffer deferred return |
| Makefile                 | Both deferral shapes, narrow counts and batched probe are lane gates               |

## Verification gates

The CountPhase model checks all sixteen flag combinations. Removing the
clear override fails `ClearHonored`; correct rerun and final source
alignment pass.

The actual no-clear mutation fails twelve JIT cases for the entry shape, and
the correct source passes. Tests vary count width, aggregate stride, epochs,
owners and scalar/b8 probing.

ASAN/UBSAN cover C code, not dynamically generated machine code. Raw
mutation logs and exact source hashes are retained.

Separate whole-process perf at SF1 records entry control/candidate counters
in `join-perf-defer-entry-physical-2026-12-17.json`.

It includes input loading, oracle, compilation, preflight and rounds; it is
not phase attribution.

The per-slot shape increases instructions from 12.573B to 15.423B, while the
entry candidate uses 12.022B in its own separate experiment.

These support inspecting generated loop work, but do not prove its exact
contribution to probe time.

## Decision log

| Evidence                                             | Decision                                                                  |
| ---------------------------------------------------- | ------------------------------------------------------------------------- |
| Correct per-slot deferral loses at both scales       | Keep the negative arm and numbers                                         |
| Entry shape leads by 2.40%/2.10% in auto-plan        | Advance explicitly at the new 1% floor                                    |
| counts32 still leads under correct clear protocol    | Retain narrow counts, with requalified smaller gains                      |
| DuckDB comparisons remain stable with corrected work | Replace prior affected comparison claims with these receipts              |
| Domain and concurrency limits remain                 | Keep default ABI behavior; do not silently expand general adaptive policy |

Receipts use
`join-grid-{defer-loop,defer-entry,narrow-safe}-sf*-late1-physical` and
`compare-q3-count-entry-sf*-t*-physical` under docs/receipts.

The next useful work is to validate repeated-key ownership at probe window
boundaries, then requalify buffer/b8 on the corrected protocol before
treating their directions as closed.

A less expensive post-barrier reset must remain a separate variable.
