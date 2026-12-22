---
id: "0046"
title: "The probe is 14.6 ms of fixed scan and 12.6 ns per attempt, and the batched path has a latent slot-conflict bug"
status: done
priority: P0
area: [join, probe, verification]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Split the probe's cost into the part that cannot move and the part that can, before choosing the next lever"
compat: "bench gains --cutoff-days so selectivity is a knob; validation and the grid refuse batch>1 with the order-preserving slot."
---

## Summary

With the order-preserving slot (`feedback/0045`) the probe is the whole cost. Sweeping
the predicate's selectivity through `--cutoff-days` separates the two terms without
changing the code:

| SF1, low hash, capacity 2M, repeats=3, all exact | attempts  | probe phase |
| ------------------------------------------------ | --------: | ----------: |
| cutoff 0 (every row passes)                      | 6,001,215 | 89.93 ms    |
| cutoff 9131 (~57% pass)                          | 3,424,196 | 66.06 ms    |
| cutoff 10450 (~2% pass)                          | 128,506   | 16.21 ms    |

A line through the two extreme points gives:

| Term                   | Value       | What it is                                                                                                                 |
| ---------------------- | ----------: | -------------------------------------------------------------------------------------------------------------------------- |
| fixed scan             | **14.6 ms** | reading `l_shipdate` for 6M rows plus the loop: cannot shrink without skipping rows                                        |
| per probe attempt      | **12.6 ns** | the table work: key compare, chain, counts, sums                                                                           |
| mismatch, middle point | **+8.5 ms** | the 57% point is 8.5 ms above the line -- the branch mispredict penalty, which peaks near 50/50 exactly as the theory says |

So at the workload's 57% pass rate the probe is ~14.6 + 43.0 + 8.5 ms, and **the table
work is the majority** (43 of 66 ms), not the scan.

## The bug this measurement exposed

`shared4_slots_lowhash_b8` (batched probe + order-preserving slot) came back **inexact:
50,189 groups differ**. Not a measurement artefact -- a real defect:

```text
batched probe, phase 1: read the entry of every lane's slot
batched probe, phase 2: resolve each lane's chain and write
two rows of one batch landing in the same slot both see "empty" -> both insert
one row's aggregates are lost
```

With the multiply-shift hash that is a 1-in-millions event per batch, which is why the
exactness gate never saw it in months of runs. With `slot = key & mask`, adjacent rows
*are* adjacent slots, so it happens constantly.

Refused in two places, both with the reason:

| Place                 | Effect                                                           |
| --------------------- | ---------------------------------------------------------------- |
| `aigen_join_validate` | a plan with `batch > 1 && low_hash` is rejected before compiling |
| grid `prepare`        | the candidate is reported rejected, not measured                 |

The latent nature of the bug is the real finding: it was in a shipped path, invisible
under the old hash, and only an order-preserving slot made it express itself.

## Probe arms measured against each other

| SF1, 15 rounds, capacity 2M | median       | relMAD | verdict                                                     |
| --------------------------- | -----------: | -----: | ----------------------------------------------------------- |
| shared4_slots_lowhash       | **58.25 ms** | 0.062  | eligible, winner                                            |
| shared4_slots_lowhash_pf4   | 58.94 ms     | 0.077  | eligible, prefetch is neutral once the access is sequential |
| shared4_slots_lowhash_b8    | refused      | -      | same-slot conflict                                          |

## Decision log

| Date       | Decision                                                                                                                                                                             |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-17 | Make selectivity a bench knob (`--cutoff-days`) instead of a constant: the two-term split is what tells you which lever is worth building.                                           |
| 2026-12-17 | Refuse `batch > 1 && low_hash` rather than fixing it in a hurry: the fix is a per-batch duplicate-slot check, which changes the probe's state machine and needs its own model entry. |
| 2026-12-17 | Next: the batched probe with a duplicate-slot check, because the table work (43 of 66 ms) is dependent loads and batching is the only lever that overlaps them.                      |

## Addendum: what it takes to reproduce the batched conflict, and why it was not done here

The refusal is the shipped behaviour.

Reproducing the defect deliberately needs the validation bypassed *after*
the plan is laid out (`aigen_join_validate` runs on the multiply-shift plan,
then the flag is flipped for codegen and the oracle), because the

validator is what stops the combination reaching the kernel.

That is not a patch, it is a state-machine change: the batched probe
resolves a batch's lanes in one emitted block chain, so the fix is a
per-batch duplicate-slot check whose behaviour has to be modelled (which

lanes serialise, what happens when a batch's last lane duplicates its first)
before it can be measured.

It belongs behind the same rule as every other state change here: **model
entry first** (an S8 for batch/duplicate-slot resolution), then the gate,
then the grid.

First attempts at a quick reproduction were reverted rather than left half-done: a gate
edited to bypass its own validator is a gate that can no longer be trusted to say no.

## Addendum 2: the order-preserving slot at full pass rate

The same sweep run with the multiply-shift hash at `--cutoff-days 2000`
(every row passes, 6,001,215 attempts) gives **221.18 ms** against **89.93
ms** for the order-preserving slot on the same work.

Independent confirmation that the probe's win in `feedback/0045` is the
access order, not the reduced work.

## Addendum 3: the mechanism is not identified yet, and S8 was withdrawn

An attempt to write the model entry (S8: "a batched probe must resolve its
lanes one after another") **failed its own mutation check**: the staged
resolver in the model did not lose an aggregate, because with an empty

table every lane of a duplicate-slot batch simply inserts.

So the model did not describe the observed defect, and an invariant that
cannot reproduce its own symptom is worse than no invariant -- it would have
been quoted as an explanation.

Withdrawn rather than weakened. What is actually known:

| Known                                                                             | Not known                                                                                    |
| --------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------- |
| the combination returns 50,189 differing groups at SF1 (exactness gate, twice)    | which write is lost, and by what                                                             |
| the single-partition gate path cannot run the combination (validation refuses it) | whether the defect is in the lane guard, the duplicate case, or the batch/window interaction |
| the multiply-shift hash never triggered it in months of runs                      | that sequential resolution alone fixes it                                                    |

The next step is a *diagnostic*, not a fix: run the combination on the small gate
dataset with the validator bypassed **inside the test binary** and print a handful of
differing groups. Only then is there something to model.

## Decision log (addendum)

| Date       | Decision                                                                                                             |
| ---------- | -------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Withdraw S8: a model that does not reproduce the symptom explains nothing.                                           |
| 2026-12-17 | Keep the refusal: an unverified combination must not be reachable just because the work of fixing it is interesting. |
| 2026-12-17 | Next probe step is the diagnostic above, on the 12k-row gate dataset where a wrong group can be printed and read.    |
