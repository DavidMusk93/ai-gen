---
id: "0022"
title: "The join has an exhaustive model now: 270 configurations, four invariants, two mutations that must fail"
status: done
priority: P0
area: [verification, join, harness]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Make the hang/ownership bug class a machine-checked property instead of a discovery made by waiting"
compat: "Adds scripts/formal_join.py (pure Python, no dependencies) and make verify; make test now runs it."
---

## Summary

Three defects in a row were found by running a measurement and waiting: an
unterminated block, a null pointer read inside JIT code, and a probe loop
with no empty slot.

The last one belongs to a state-machine bug class that costs hours every
time. It is now a model:

| Invariant | Meaning                                                 | Where it is enforced                                 |
| --------- | ------------------------------------------------------- | ---------------------------------------------------- |
| S1        | a partition's table holds only keys it owns             | the `key & (P-1) == partition_index` guard           |
| S2        | a probe never hits a key that is absent                 | the chain compares the stored key, not just the slot |
| S2b       | a probe never misses a present key while a slot is free | insert places every owned key until full             |
| L1        | every probe returns within capacity steps               | the `steps > mask` bound                             |

| Check                               | Result                                                        |
| ----------------------------------- | ------------------------------------------------------------- |
| configurations enumerated           | 270 (sizes 1-9, key counts 1-5, two hashes, 1/2/4 partitions) |
| partition tables built              | 630                                                           |
| violations                          | **0**                                                         |
| full tables reached                 | 90 -- and keys are dropped **only** there                     |
| mutation A: probe bound removed     | detected (4 non-terminating walks)                            |
| mutation B: partition guard removed | detected (30 S1 violations)                                   |

The mutation rows are the point. A model that cannot fail proves nothing, so both
overrides the kernel depends on are removed in turn and the checker has to find the
counterexample.

## The consequence the model proved for us

A key can be dropped **only** when the table is full.

That is not a comment in the code anymore: the enumeration shows it, and it
turns "the harness must keep capacity above the expected key count" from a
convention into a derived requirement.

The bounded probe then converts a violation into a visible wrong answer
instead of a hang.

## What this replaces

| Before                                   | After                                         |
| ---------------------------------------- | --------------------------------------------- |
| run a measurement, wait, time out, guess | `make verify` in under a second               |
| the hang surfaced as a shell timeout     | it surfaces as a mutation that must be caught |
| capacity floor was folklore              | it is printed by the model with its evidence  |

## Decision log

| Date       | Decision                                                                                                                                                                                                 |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Model the kernel's *actual* semantics, including the bounded probe and the "drop on full" behaviour, instead of an idealised hash table. A model of a different algorithm proves nothing about this one. |
| 2026-12-17 | Keep the model dependency-free (Python standard library only) and sub-second, so `make test` can run it on every commit rather than in a special job.                                                    |
| 2026-12-17 | Every override the kernel relies on is mutated in the same script. Passing invariants plus failing mutations is the only combination that counts.                                                        |
| 2026-12-17 | The invariant table now sits at the top of `src/aigen_join_codegen.c`, next to the code responsible for each one.                                                                                        |
