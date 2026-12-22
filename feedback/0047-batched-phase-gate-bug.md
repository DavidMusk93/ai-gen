---
id: "0047"
title: "The batched probe ignored run_probe, so every two-phase arm counted each row twice"
status: done
priority: P0
area: [join, probe, verification]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Find the real cause of the lowhash+batch mismatch instead of modelling the wrong one"
compat: "Batched probe header gains the run_probe gate; the batch+low_hash refusal is removed (the combination was never the problem); the gate gains a case that would have caught it."
---

## Summary

`feedback/0046` recorded `shared4_slots_lowhash_b8` as inexact and blamed a
same-batch slot conflict. That was wrong.

The diagnostic built here (partitioned, two phases, validator bypassed
inside the test binary) reproduced a **doubling**, and the doubling appeared
with the multiply-shift hash too -- so it had nothing to do with

slots.

```text
batched probe header before:   more = probe_index < window_high
scalar probe header:           more = run_probe && probe_index < window_high
```

The batched header never checked `run_probe`. Any caller that runs the build
phase alone -- the grid's two-phase arms, the bench's phase split --
**probed anyway**, so every row was counted once per phase.

With four owners the diagnosis looked like "counts are 8 instead of 4", i.e.
exactly a factor of two.

| Diagnostic (12k rows, 4096 slots)        | before the fix     | after |
| ---------------------------------------- | ------------------ | ----- |
| batch 2, 1 worker                        | exact              | exact |
| batch 2, 4 slot-range owners, two phases | **counts doubled** | exact |
| batch 8, 4 owners                        | **counts doubled** | exact |
| batch 8, 4 owners, multiply-shift hash   | **counts doubled** | exact |

The last row is what identified the mechanism: a hash-independent bug cannot be a
slot-conflict bug.

## Why the earlier conclusion was wrong, and what it cost

| Claim in 0046                                                | Reality                                                                                                           |
| ------------------------------------------------------------ | ----------------------------------------------------------------------------------------------------------------- |
| "two rows of one batch landing in the same slot both insert" | not the cause; the doubling is phase-level, not lane-level                                                        |
| "invisible under the multiply-shift hash"                    | it was *visible* under both hashes -- nobody had run a batched arm with split phases at a scale where it mattered |

The cost was a wrong refusal (batch + order-preserving slot, which is fine) shipped in
two places. Both are removed.

## The gate case that pins it

`make test-lane` now runs the batched plan through the same exactness
comparison, so a header that forgets a phase gate fails in 0.2 s instead of
surviving months of whole-run measurements: the bench always ran both

phases together, which is exactly why only the grid's two-phase arms ever
saw it.

## Measurement after the fix

| SF1, capacity 2M         | 15 rounds               | 21 rounds               |
| ------------------------ | ----------------------: | ----------------------: |
| shared4_slots_lowhash    | 72.33 ms (relMAD 0.222) | 63.95 ms (relMAD 0.183) |
| shared4_slots_lowhash_b8 | 67.43 ms (relMAD 0.142) | 66.23 ms (relMAD 0.174) |

Both are inexact-free and both runs are too noisy to rank (relMAD > 0.100 in
all four numbers). Batching is therefore **not yet shown to help the
probe**: the two runs disagree on the sign of the difference.

Recorded as unresolved, with the fix in place so the next quiet run measures
the real thing.

## Decision log

| Date       | Decision                                                                                                                                               |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-17 | Build the diagnostic before the model: the first model (S8) failed its mutation check because it described a mechanism that was not the one operating. |
| 2026-12-17 | Remove both refusals: they encoded a wrong theory, and a refusal that outlives its evidence is worse than none.                                        |
| 2026-12-17 | Add the two-phase gate case to `make test-lane`, because the bench's habit of running both phases together hid this for the project's whole history.   |
| 2026-12-17 | Do not claim batching helps: the two qualified runs disagree. Next quiet host, first measurement.                                                      |
