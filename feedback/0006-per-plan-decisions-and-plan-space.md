---
id: "0006"
title: "Decisions are per plan; broadening the plan space found a 41.7% win and four harness bugs"
status: done
priority: P1
area: [plan, measurement, codegen]
created: 2026-12-16
updated: 2026-12-16
target_gain: "A decision unit that matches the question, a plan space that covers a selective query, and the harness bugs that only a broader space exposes"
compat: "Plan gains a predicate list (up to four conjuncts, integer or f64 columns) and may have no group keys; auto-bench and auto-plan decide per plan, not globally."
---

## Summary

Two changes, one measurement story.

**The plan space was too narrow.** Every round so far measured Q1 variants: a
98.6%-selective predicate, six or eight aggregates, a closed group domain. That
is one point in the space, and every strategy was being judged at that point.

The plan now supports a **conjunctive predicate list** (up to four, integer
or f64 columns) and **no group keys** (a plain aggregate), and the space
gained two shapes: `q6` (a date range, a discount band, one

aggregate, about 4.2% of rows) and `probe_scan` (the cost probe). The
result:

| Plan       | Rows kept | Winner             | Margin over next strategy | Why                           |
| ---------- | --------: | ------------------ | ------------------------: | ----------------------------- |
| `q1`       | 98.6%     | `vec4/O3`          | 17.21%                    | accumulator traffic dominates |
| `q1x`      | 98.6%     | `vec4/O3`          | 20.57%                    | same, 24 groups               |
| `q1_noavg` | 98.6%     | `vec4/O2`          | 20.56%                    | same, fewer aggregates        |
| **`q6`**   | **4.2%**  | **`prefilter/O3`** | **41.71%**                | selective: compaction pays    |

The prefilter strategy, **rejected for Q1 in feedback/0004**, wins Q6 by
41.7%.

That is the model from 0004 being tested rather than assumed: it said
prefilter pays when the predicate is selective, and it does, by a wide
margin.

The candidate was not deleted when it lost; that decision is what made this
one recoverable.

21 rounds, 8 candidates, all 8 eligible, 4 of 4 plans resolved.

## Four harness bugs this round exposed

| Bug                                 | Symptom                                                                                                                                        | Fix                                                                                                                                                  |
| ----------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------- |
| candidate grid truncation           | 5 plans x 4 strategies x 2 opt levels = 40 > cap 32, so `q6/prefilter` was silently **absent** from the receipt — and prefilter is q6's winner | cap raised to 64; hitting the cap sets `grid_truncated`, refuses the run (exit 2) and says so in the receipt                                         |
| one candidate is not a confirmation | a `--only` round with one candidate per plan reported "resolved", margin 0.00%                                                                 | `single_candidate` is explicit; such a plan is not resolved, and auto-plan now always carries the plan's best different strategy into the next round |
| index 0 as "none"                   | `q1`'s winner was written as `"winner": null` because candidate index 0 doubled as the empty sentinel                                          | explicit `found` flag                                                                                                                                |
| uninitialised per-plan records      | a 0% margin printed "single candidate" while `resolved` was true                                                                               | zero-initialise, and set `single_candidate` explicitly                                                                                               |

Each is a way for a harness to look like it decided something. They were all
found by widening the space, not by reviewing the code.

## Rounds versus host noise

Under the same host load, 15 rounds left 5 of 8 candidates above relMAD 0.10
and the run resolved nothing; 21 rounds on the same candidates resolved all
four plans.

The harness behaved correctly in both cases (it refused to rank unstable
numbers), but the lesson is reusable: on this shared 4 vCPU host with
services resident, a confirmation round needs 21 rounds or fewer

candidates. Recorded in the receipts, not just here.

## Architecture / Flow

```text
plan = predicates[1..4] + group keys[0..4] + aggregates[1..8]
        |                                   |
        |   no keys -> one group            |   declared domains -> index
        v                                   v
   predicate conjunction            group index (or slot 0)
        |                                   |
        +---------------+-------------------+
                        v
        strategies: scalar | branchless | unroll4 | masked_simd
                    prefilter | pipelined | vec4
                        |
              auto-bench: per-plan winner + margin
                        |
              auto-plan: per-plan carry + next round with the runner-up
```

## Code targets

| Path                                    | Role                                                          |
| --------------------------------------- | ------------------------------------------------------------- |
| `include/aigen.h`                       | predicate list, per-column comparison type, no-group plans    |
| `src/aigen_plan.c`                      | positional predicate layout, per-type predicate evaluation    |
| `src/aigen_codegen.c`                   | predicate conjunction emission (integer and f64 paths)        |
| `src/aigen_plans.c`                     | `q6`, `probe_scan`, and the Q1 shapes on the new API          |
| `src/aigen_autobench.c`                 | per-plan decisions, truncation refusal, single-candidate flag |
| `scripts/auto_plan.py`                  | per-plan carry, runner-up in the next round, cost split       |
| `docs/receipts/autobench-r10..r13.json` | the rounds behind the table                                   |

## Verification gates

| Gate                           | Proves                                                                               |
| ------------------------------ | ------------------------------------------------------------------------------------ |
| `make test` / `make test-filc` | predicate validation, positional layout, reference aggregation, both toolchains      |
| exactness                      | every candidate matches the oracle's counts and sums (Q6 included: 25,208 rows kept) |
| per-plan margin                | each plan's winner leads its next different strategy by >= 3%                        |
| truncation                     | a capped grid refuses to decide                                                      |
| cross-engine                   | Q6 compared with DuckDB by the same script; zero mismatches                          |

## Decision log

| Date       | Decision                                                                                                                                                                                                                         |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-16 | Add predicates and no-group plans to the plan schema instead of adding a second "query" object: a plan is still one struct, and the generator still has no parser.                                                               |
| 2026-12-16 | Predicate columns are positional in the layout even when two predicates share a column. Deduplicating them silently shifted the mapping and dropped every Q6 row — caught because the reference aggregator reported zero groups. |
| 2026-12-16 | The decision unit is the plan. Comparing Q6's two aggregates with Q1's eight ranks a smaller job as faster; that is not a comparison.                                                                                            |
| 2026-12-16 | The prefilter strategy stays implementable after losing Q1 twice, and wins Q6 by 41.7%: a rejected candidate is a conditional statement about a workload, not a verdict about a mechanism.                                       |
| 2026-12-16 | Next gap is `hash_group`, the open-domain aggregate: the plan space currently proves the generator beats a general engine only where the group domain is closed. That is the honest boundary and the next thing to test.         |
