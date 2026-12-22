---
id: "0017"
title: "The join now has a candidate grid: paired rounds confirm the local verdicts and clear the way for the structural one"
status: done
priority: P0
area: [process, join, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Restore the measurement discipline on the join, and let auto_plan decide instead of a hand-picked candidate"
compat: "Adds src/aigen_join_grid.c and a JOIN_GRID_RECEIPT entry point in the join bench; candidates vary one thing at a time."
---

## Summary

feedback/0016 recorded that the join work had left the loop. This round puts it
back: six candidates, paired rounds, relMAD eligibility, a receipt in the same
schema `aigen_autobench` writes, and `scripts/auto_plan.py` deciding.

| Candidate (SF0.1, 9 paired rounds) | median       | relMAD | verdict         |
| ---------------------------------- | -----------: | -----: | --------------- |
| **baseline**                       | **12.08 ms** | 0.047  | carried         |
| filter                             | 13.12 ms     | 0.015  | +8.6%, dropped  |
| prefetch2                          | 13.28 ms     | 0.016  | +9.9%, dropped  |
| prefetch4                          | 14.39 ms     | 0.033  | +19.1%, dropped |
| filter+prefetch2                   | 15.76 ms     | 0.021  | +30.5%, dropped |
| filter+prefetch4                   | 16.31 ms     | 0.055  | +35.1%, dropped |

| Candidate (SF1, 9 paired rounds) | median    | relMAD | verdict                             |
| -------------------------------- | --------: | -----: | ----------------------------------- |
| baseline                         | 158.96 ms | 0.037  | within margin of `filter`           |
| filter                           | 159.63 ms | 0.080  | carried (tie broken by compile CPU) |
| prefetch2                        | 198.12 ms | 0.043  | +24.1%, dropped                     |
| prefetch4                        | 223.43 ms | 0.035  | +40.5%, dropped                     |
| filter+prefetch2                 | 210.39 ms | 0.011  | +31.8%, dropped                     |
| filter+prefetch4                 | 228.02 ms | 0.025  | +43.4%, dropped                     |

The verdicts agree with the ad-hoc rounds, which is the point: they now come
from a protocol that rejects unstable numbers instead of from a single arm
on a loaded host.

Every candidate was stable this time (relMAD <= 0.08), so the round
resolved.

## What the loop decided, and what it did not

| Question                        | Decision                                                                                                                         |
| ------------------------------- | -------------------------------------------------------------------------------------------------------------------------------- |
| is the runtime filter worth it? | no at SF0.1 (+8.6%); at SF1 it is a tie with the baseline (0.4% apart), so it is neither adopted nor rejected on speed           |
| is prefetch worth it?           | no: monotonically worse with distance, at both scales                                                                            |
| what ships?                     | `q3/baseline` at SF0.1, `q3/filter` at SF1 by tie-break only -- i.e. the loop says the two are the same kernel for this workload |

## The structural candidate is now named, not guessed

`aigen_join_grid` measured only what the kernel can vary. The gaps list now names
what it cannot:

| Gap             | State                                                                                                                               |
| --------------- | ----------------------------------------------------------------------------------------------------------------------------------- |
| `parallel_join` | key partitioning is implemented in the kernel (each instance owns `key & (P-1) == p`); the thread harness and the merge are missing |
| `vector_probe`  | batching probe rows so several slots resolve together                                                                               |

Neither is in this round's candidate set, because a candidate that cannot be
measured is not a candidate. That is the rule from 0016, applied.

## Verification gates

| Gate                                              | Proves                                                                                                                             |
| ------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
| exactness per candidate                           | every candidate is compared against the reference (dense + sort + merge) before it is timed; a single mismatch marks it ineligible |
| paired rounds                                     | forward/reverse alternation, one visit per candidate per round                                                                     |
| relMAD gate                                       | 0.10; every number in the tables above carries its own relMAD                                                                      |
| `make test` / `make test-lane` / `make test-filc` | unchanged gates still pass                                                                                                         |

## Decision log

| Date       | Decision                                                                                                                                                                               |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | The grid lives next to the bench and writes the auto-bench schema, so `auto_plan.py` needs no special case: one decision engine for single-table and join plans.                       |
| 2026-12-17 | Candidates vary exactly one dimension (filter, prefetch distance), per the rule from 0016.                                                                                             |
| 2026-12-17 | Partitioning stays out of the candidate list until the thread harness exists: the kernel support is there, the measurement is not, and an unmeasured candidate is a wish.              |
| 2026-12-17 | SF1's tie between `baseline` and `filter` is recorded as a tie. A 0.4% difference at a 3% margin is not evidence, and calling it one would repeat the mistake this note exists to fix. |
