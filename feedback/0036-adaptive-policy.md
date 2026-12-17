---
id: "0036"
title: "The plan is a function of cardinality and free memory, and the receipts check the function"
status: done
priority: P0
area: [join, policy, verification]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Replace 'pick a fixed winner' with a policy whose output changes with the data, and prove it against the receipts"
compat: "New src/aigen_join_policy.c + aigen_join_choose(); build/test_join_policy (6 cases + a CLI that prints the decision); scripts/check_policy.py; make check-policy; CI step."
---

## Summary

Everything measured so far says the same thing: there is no fixed winner.

| Lever                                 | Measured outcome             | What it depends on                                                 |
| ------------------------------------- | ---------------------------- | ------------------------------------------------------------------ |
| key partitioning vs slot partitioning | 0.960 -> 0.377 of DuckDB     | how much of the probe scan is duplicated, i.e. group count vs rows |
| batching the probe (8 rows)           | +40% slower                  | chain depth, which is a function of load factor                    |
| prefetch                              | -7.5% at SF1, +10% at SF0.1  | table size relative to cache                                       |
| compact aggregate stride              | 13.4% at SF2, nothing at SF1 | table bytes                                                        |
| shipdate clustering                   | 2x slower on the join        | which column the query joins on                                    |

So the decision is now a **function of measured inputs** (`aigen_join_choose`), not a
constant in a harness:

```text
groups_estimate, cores, mem_available, aggregate_count, carried_count
        |
        v
capacity = next_pow2(1.3 x groups)          (S2: capacity > groups)
table_bytes = capacity x (4 + 8*stride + 8 + 4*carried)
        |
        +-- table_bytes > mem_available/2 --> reject (shrink, spill or free memory)
        |
        +-- groups < 65,536 or capacity < 131,072 --> one owner
        |
        +-- table_bytes >= 48 MB --> compact stride, else the fixed stride
        |
        v
candidate name: shared{owners}_slots[_compact]
```

## The policy is checked against the receipts, not against my taste

`scripts/check_policy.py` asks the binary what it would choose and compares it with
the fastest eligible arm of a receipt. Both scale receipts pass, and the *output
differs between them* -- which is the point:

| Receipt                                                                | Measured winner       | Policy says           | Matches |
| ---------------------------------------------------------------------- | --------------------- | --------------------- | ------- |
| `join-grid-slots-2026-12-17.json` (SF1, 726,663 groups, 28 MB table)   | shared4_slots         | shared4_slots         | yes     |
| `join-grid-sf2-compact-2026-12-17.json` (SF2, 1,455,819 groups, 56 MB) | shared4_slots_compact | shared4_slots_compact | yes     |

`make check-policy` runs both; CI runs it too. A policy that drifts from the
evidence now fails a gate instead of silently steering the next measurement.

The threshold that makes the two cases differ is the 48 MB one, taken from
`feedback/0033` (13.4% at 56 MB, nothing at 28 MB). It is a *measured* threshold
with a cited receipt, not a plausible round number.

## What the policy does with memory fluctuation

| Situation                                     | Policy                  | Why                                                                            |
| --------------------------------------------- | ----------------------- | ------------------------------------------------------------------------------ |
| free memory halves (table now > half of free) | reject, with the reason | a swap-bound run produces a number that cannot decide anything (feedback/0019) |
| fewer cores than owners                       | owners = cores          | measured: 4 owners on 2 cores measured no better than 2                        |
| group count below the partitioning floor      | one owner, no barrier   | a barrier on 8,000 groups costs more than it saves                             |

## What is still missing, and is recorded as missing

* **selectivity-driven shape**: `prefilter` won at Q6 (4.2% selectivity, +41.7%) and
  lost at Q1 -- the same mechanism, opposite verdicts. The join kernel has no
  compaction arm yet, so the policy has nothing to choose there and says so instead
  of pretending;
* **runtime feedback**: the policy reads free memory once, before the run. A probe
  that starts thrashing mid-scan is not detected; that needs a progress-based
  fallback, not a rule.

## Decision log

| Date       | Decision                                                                                                                                                                                          |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Make the policy a C function with a CLI, not a Python heuristic: the harness and the checker must run the *same* rule.                                                                            |
| 2026-12-17 | Every threshold cites a receipt; the ones without one (partition floors) are marked as floors and are conservative.                                                                               |
| 2026-12-17 | Cases in `test_join_policy` are the measured scales, so a change to the rule breaks the case whose measurement it contradicts.                                                                    |
| 2026-12-17 | Next: the selectivity arm (compaction on the probe) is the one lever with a known 41.7% precedent -- build it behind the policy so the two verdicts can be reconciled by data, not by preference. |
