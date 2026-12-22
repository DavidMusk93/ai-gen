---
id: "0013"
title: "Join cost split: probe is two thirds, and unsuccessful lookups walk the chain"
status: done
priority: P1
area: [join, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Attribute the join's cost to build and probe with one generated module, and find out whether the chain or the memory footprint is the binding constraint"
compat: "Adds phase flags to the join io and multiply-shift hashing to both the kernel and the reference; aigen_join_stats now reports chain steps."
---

## Summary

The join kernel from feedback/0012 lost to DuckDB at SF1. This round attributes
that cost instead of guessing: one generated module contains both phases, and two
io flags decide which one runs, so build-only and probe-only are the same code.

SF1 (1.5M orders x 6M line items, 726,663 groups, capacity 2^20):

| Measurement                         | Value                       |
| ----------------------------------- | --------------------------: |
| kernel, both phases                 | 144.7-172.7 ms (three runs) |
| build phase only                    | 54.5-59.7 ms                |
| probe phase only (table prebuilt)   | 91.0-98.8 ms                |
| probe chain, extra steps per lookup | **4.67**                    |
| build chain, extra steps per insert | 0.84                        |
| DuckDB 1.1.3, same query            | 130.06 ms                   |

Probe is about two thirds of the kernel, and the chain number says why: at a
load factor of 0.69 the *unsuccessful* lookups (line items whose order is
outside the date bound) walk an average of 4.7 extra slots each,

because linear probing has to reach an empty slot to prove absence.

## The capacity trade, measured

| Capacity | load factor | probe chain | build        | probe        | kernel         |
| -------- | ----------: | ----------: | -----------: | -----------: | -------------: |
| 2^20     | 0.69        | 4.67        | 54.5-59.7 ms | 91.0-98.8 ms | 144.7-172.7 ms |
| 2^21     | 0.35        | **0.11**    | 81-171 ms    | 60-157 ms    | 160-353 ms     |

Growing the table does exactly what the model says: chains disappear (4.67
-> 0.11) and the probe phase gets faster.

But the working set doubles, the build phase pays for it, and the total
becomes *unstable* (three runs of the same binary spanned 160-353 ms on this
host). On a memory-constrained machine, shrinking the table wins.

## What this changes about the next candidate

feedback/0012 assumed the chain was long because the hash was `key & mask`
and that multiply-shift would fix it.

Multiply-shift is now in both the kernel and the reference (identical, and
exactness still holds), and the chain at a fixed capacity is a property of
the **load factor**, not of the mixing: 4.67 extra steps at 0.69 is

what linear probing does for misses.

So the next lever is not "a better hash" but one of:

| Candidate                                | Mechanism                                              | Why it should help                                                 |
| ---------------------------------------- | ------------------------------------------------------ | ------------------------------------------------------------------ |
| bloom filter on build keys               | a 2 MiB bitset; a miss stops before touching the table | removes the 4.7-step miss chain without growing the table          |
| dense group ids                          | store a 24-bit group id instead of a 32-bit key        | halves the table footprint, so the same capacity fits more cache   |
| larger capacity on a machine with memory | 2^21                                                   | measured above: chains vanish, but this host cannot hold it stably |

## Harness notes

| Detail                                    | Reason                                                                         |
| ----------------------------------------- | ------------------------------------------------------------------------------ |
| phase split via io flags, not two symbols | one module, one compile, and the two arms differ only in a branch              |
| chain counters live in the reference      | the kernel is the thing being measured; instrumenting it would change its code |
| three runs reported, not the best         | the two-capacity table above is only honest with its spread                    |

## Verification gates

| Gate                                              | Proves                                                                      |
| ------------------------------------------------- | --------------------------------------------------------------------------- |
| exactness                                         | 0 mismatched groups at SF0.1 (72,619) and SF1 (726,663) with multiply-shift |
| DuckDB                                            | top-10 answer identical                                                     |
| `make test` / `make test-lane` / `make test-filc` | join validation + reference, with and without the lane                      |

## Decision log

| Date       | Decision                                                                                                                                                                                         |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| 2026-12-17 | Split phases with runtime flags instead of generating two modules: the earlier conditional-block version left unterminated blocks and cost more debugging than the split saves.                  |
| 2026-12-17 | Keep multiply-shift even though it did not fix the miss chains: it makes the probe distribution independent of the key space, and the chain cost is now correctly attributed to the load factor. |
| 2026-12-17 | Keep capacity 2^20 for SF1. The larger table removes chains but this host cannot hold it stably, and a benchmark whose arm varies by 2x is not a comparison.                                     |
| 2026-12-17 | Next: bloom filter on the build side, because it attacks the measured miss chain without growing the table -- the one lever the data supports on this machine.                                   |
