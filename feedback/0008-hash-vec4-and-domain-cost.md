---
id: "0008"
title: "hash_vec4 closes the open-domain gap, and the domain costs ±4%"
status: done
priority: P1
area: [codegen, measurement, plan]
created: 2026-12-16
updated: 2026-12-16
target_gain: "One accumulator lever applied to the hash path, and a domain comparison that holds accumulation style constant"
compat: "Adds AIGEN_STRATEGY_HASH_VEC4 and aigen_strategy_is_hash; the open-domain plan is now rankable because it has two strategies to compare."
---

## Summary

feedback/0007 measured open-domain grouping against the *scalar*
closed-domain kernel and found +0.2%.

That comparison was honest but incomplete: the closed plan's winner
accumulates four aggregates per vector operation, and the hash kernel was
still summing scalars.

The gap auto-plan named was exactly this (`hash_group_vec4`), so it was
implemented and measured.

| Candidate                                 | median (SF0.1, 21 rounds) | ns/row |
| ----------------------------------------- | ------------------------: | -----: |
| `q1x_open/hash_group` (scalar accumulate) | 8.589 ms                  | 14.30  |
| `q1x_open/hash_vec4` (vector accumulate)  | 7.274 ms                  | 12.11  |
| difference                                | **15.3% faster**          | —      |

With the lever applied on both sides, the domain comparison becomes:

| Accumulation | closed domain | open domain   | hashing overhead |
| ------------ | ------------: | ------------: | ---------------: |
| scalar       | 15.304 ns/row | 14.729 ns/row | -3.8%            |
| vec4         | 12.640 ns/row | 13.117 ns/row | **+3.8%**        |

The two signs disagree and the magnitudes are a few percent: **hashing costs
about nothing at this cardinality**.

The honest summary is the one 0007 arrived at and this round confirms: the
generator's advantage is the accumulator layout plus what the plan knows,
not the domain being closed.

And the number that matters — 3.8% — is now measured with the rest of the
kernel held constant, which is the only way that sentence is allowed to be
printed.

## r16: five plans, five decisions

| Plan       | Winner         | Lead over next strategy |
| ---------- | -------------- | ----------------------: |
| `q1`       | `vec4/O2`      | 15.66%                  |
| `q1x`      | `vec4/O3`      | 18.53%                  |
| `q1_noavg` | `vec4/O3`      | 23.61%                  |
| `q6`       | `prefilter/O2` | 34.33%                  |
| `q1x_open` | `hash_vec4/O2` | 18.56%                  |

The open-domain plan is no longer a diagnostic: it has two applicable strategies,
so it can be ranked like any other. The probe plan stays diagnostic because it
does less work by construction.

## The bug that made the first attempt look like a data bug

`hash_vec4` produced correct `io` contents and a completely wrong
comparison: every group reported `key=0`.

The kernel was fine; the *harness* canonicalised results with two checks
written as `strategy == AIGEN_STRATEGY_HASH_GROUP`, and the new strategy was
not in either.

Counts and sums matched, group numbering did not, and the output looked like
the kernel had lost its keys.

| Rule                                        | Detail                                                                                                            |
| ------------------------------------------- | ----------------------------------------------------------------------------------------------------------------- |
| one predicate for "is this a hash strategy" | `aigen_strategy_is_hash()`, used by the reference dispatch, the bench, and the auto-bench canonicalisation        |
| the kernel's own state was the evidence     | reading `io.keys[]` directly showed every key present, which located the fault in the comparison, not the codegen |

## Code targets

| Path                                         | Role                                                             |
| -------------------------------------------- | ---------------------------------------------------------------- |
| `include/aigen.h`                            | `AIGEN_STRATEGY_HASH_VEC4`, `aigen_strategy_is_hash`             |
| `src/aigen_plan.c`                           | strategy validation, reference dispatch, canonicalisation helper |
| `src/aigen_codegen.c`                        | the hash loop's accumulate step selects scalar or vec4           |
| `src/aigen_bench.c`, `src/aigen_autobench.c` | canonical key handling through the helper                        |
| `scripts/auto_plan.py`                       | `domain_split` with matched accumulation pairs                   |
| `docs/receipts/autobench-r16.json`           | the round                                                        |

## Verification gates

| Gate                           | Proves                                                                     |
| ------------------------------ | -------------------------------------------------------------------------- |
| `make test` / `make test-filc` | plan validation: hash strategies refuse closed keys and vice versa         |
| exactness                      | `hash_group` and `hash_vec4` produce the same digest as the open reference |
| r16                            | five plans resolved, each with a different-strategy runner-up              |
| domain split                   | two matched pairs, both reported, signs included                           |

## Decision log

| Date       | Decision                                                                                                                                                                    |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-16 | Implement the gap before drawing a conclusion about hashing: a comparison between a scalar hash kernel and a vector closed kernel measures the accumulator, not the domain. |
| 2026-12-16 | Report both matched pairs (scalar and vec4) instead of choosing the one that supports a narrative. The signs differ, which is itself the finding: the effect is small.      |
| 2026-12-16 | Promote the open-domain plan from diagnostic to rankable once it has two strategies. A plan is diagnostic when a comparison is impossible, not when it is inconvenient.     |
| 2026-12-16 | Next gaps: `vec8_accumulate` (two vector updates for eight aggregates) and `prefilter_vec4` (q6's winner still accumulates scalar).                                         |
