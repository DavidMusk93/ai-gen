---
id: "0002"
title: "The autonomy loop: auto-bench decides, auto-plan chooses the next round"
status: done
priority: P1
area: [measurement, plan, codegen, tooling]
created: 2026-12-16
updated: 2026-12-16
target_gain: "Optimization direction comes from paired measurements and a written plan, not from a reviewer's opinion"
compat: "Adds aigen_autobench and scripts/auto_plan.py; the plan struct gains a strategy field. Existing bench output keeps its schema."
---

## Summary

Three code-generation strategies and three plan shapes were measured against each
other in one protocol, and the direction of the next round was computed from the
receipt. Nobody picked the winner.

| Round   | Candidates                                 | Rounds | Outcome                                                                   |
| ------- | -----------------------------------------: | -----: | ------------------------------------------------------------------------- |
| r1      | 18 (3 plans x 3 strategies x 2 opt levels) | 9      | winner `q1_noavg/scalar/O2` 6.96 ms, leading by 17.8%                     |
| plan r1 | —                                          | —      | keep 1, drop 14 with numbers, retry 3 unstable, name the missing strategy |
| r2      | 4 (`q1_noavg` scalar/branchless x O2/O3)   | 15     | `q1_noavg/scalar` 6.18-6.29 ms; lead 1.75% < 3% margin                    |
| plan r2 | —                                          | —      | carried forward `q1_noavg/scalar/O3`, tie broken by compile CPU           |

Measured decisions that came out of the loop:

| Question the loop asked             | Answer from the receipt                                                                                                                                                        |
| ----------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Does branchless accumulation pay?   | No. 20-23% slower than the branchy scalar loop on both plans: the predicate is 98% predictable, so the branch is nearly free while always-accumulating eight aggregates is not |
| Does 4-row unrolling pay?           | No. 17-18% slower on `q1_noavg`; the extra code and the discarded-slot arithmetic cost more than the loop overhead they remove                                                 |
| Is `AVG` worth an accumulator slot? | No. Dropping the two AVG aggregates (derivable from SUM and COUNT) is a 18.7% win at `q1` — a **plan** decision the generator could not have made by itself                    |
| Does a third group key hurt?        | Yes, 31-38% slower (`q1x`, 24 groups): the group index grows from two compares to three and the accumulator block leaves the hot registers                                     |
| O2 or O3?                           | Not decidable at a 3% margin after 15 rounds (1.75% lead). Tie broken by compile CPU (21.3 ms vs 24.2 ms), recorded as a tie, not as a speed win                               |

## Architecture / Flow

```text
          candidate set = plans x strategies x opt levels
                          |
                          v
      [aigen_autobench]  prepare: compile + exactness vs oracle
                          |
                          v
        paired measurement: round r, forward on even r, reversed on odd r
                          |
                          v
        median, relMAD -> eligibility (relMAD <= 0.10)
                          |
                          v
        winner = fastest eligible, only if it leads by >= margin
                          |
                receipt JSON + exit code
                          |
                          v
      [scripts/auto_plan.py]  keep / drop / retry / unresolved / gaps
                          |
                          v
        next round: --only plan:strategy:opt --rounds N
                          |
                          v
              (repeat; every artefact is committed)
```

## What the loop refused to do

| Temptation                                 | Why it was refused                                                                                                                                                  |
| ------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Rank an unstable candidate                 | `q1_noavg/scalar/O3` measured relMAD 0.43 in r1 on a shared vCPU; a median that unstable is not a measurement, so it was retried with more rounds instead of ranked |
| Call a 1.75% lead a winner                 | The declared margin is 3%; below it the receipt says `no-winner-below-margin` and exits 2                                                                           |
| Let the tie block progress                 | The tie is broken by the next measured cost (compile CPU, then object bytes), and the plan records the criterion so the choice is auditable                         |
| Keep a candidate because it is interesting | Dominated candidates leave the search with the percentage that dropped them                                                                                         |

## Code targets

| Path                              | Role                                                                      |
| --------------------------------- | ------------------------------------------------------------------------- |
| `src/aigen_autobench.c`           | candidate preparation, paired measurement, eligibility, decision, receipt |
| `scripts/auto_plan.py`            | keep/drop/retry/unresolved/gap rules and the next command                 |
| `src/aigen_plans.c`               | the three plan shapes, shared by bench, auto-bench and comparison         |
| `src/aigen_codegen.c`             | the three strategies (scalar, branchless, unroll4)                        |
| `docs/receipts/autobench-r*.json` | the raw receipts the decisions came from                                  |
| `docs/receipts/autoplan-r*.json`  | the plans, including what was dropped and why                             |

## Verification gates

| Gate                        | Proves                                                                           |
| --------------------------- | -------------------------------------------------------------------------------- |
| exactness inside auto-bench | every candidate must match the oracle digest before it is timed                  |
| paired rounds               | each round visits every candidate once, direction alternating                    |
| eligibility                 | relMAD gate, so a jittery candidate cannot win by accident                       |
| margin                      | a winner exists only above the declared margin; otherwise exit 2                 |
| committed artefacts         | receipts and plans are in the repository, so a re-run can be diffed against them |

## Decision log

| Date       | Decision                                                                                                                                                                                                                                                                                   |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-16 | The candidate set is a cross product, not a hand-picked list: plan shapes and opt levels are part of the search, because "drop the derived aggregates" turned out to be the largest single win and it is a plan decision.                                                                  |
| 2026-12-16 | auto-bench keeps every candidate's engine alive during the paired phase; r1 measured 6.96 ms for the winner while r2 measured 6.29 ms for the same binary, so isolation matters more than the extra memory.                                                                                |
| 2026-12-16 | A candidate that fails exactness is rejected before timing, and its rejection is written into the receipt. A wrong kernel that is fast is the most expensive kind of false positive.                                                                                                       |
| 2026-12-16 | auto-plan may not invent a winner: with no eligible candidate, or a lead below the margin after the bumped round, it either retries with more rounds or breaks the tie by a measured secondary cost.                                                                                       |
| 2026-12-16 | The receipts and plans are committed under `docs/receipts/`. A decision whose evidence is only in a terminal scrollback is not a decision the next agent can audit.                                                                                                                        |
| 2026-12-16 | Next candidate to implement: `masked_simd` (four rows per group mask with vector compares). The measured cost of all-accumulate (20-23%) is the upper bound of what the loop is willing to spend on branchlessness, and vector compares are how that bound is supposed to be brought down. |
