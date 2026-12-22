---
id: "0007"
title: "Open-domain grouping works, and the closed domain turns out not to be the moat"
status: done
priority: P1
area: [plan, codegen, measurement]
created: 2026-12-16
updated: 2026-12-16
target_gain: "Remove the assumption that the generator needs a compile-time group domain, and measure what hashing actually costs"
compat: "Adds AIGEN_STRATEGY_HASH_GROUP, open group keys (value_count == 0), a key column in the kernel ABI, and q1x_open as a diagnostic plan."
---

## Summary

Every result so far rested on an assumption stated in feedback/0001: the
generated kernel wins because the group domain is closed at compile time, so
a row's group is an index computation and not a hash.

That assumption is now measured, and it is **wrong in the interesting way**.

The plan schema accepts group keys with no declared domain. A row's key is
packed into a 32-bit value and linear-probed in a 62-slot table carried in
the ABI struct.

`q1x_open` is the same query as `q1x` with the domains undeclared, so the
two kernels differ only in how a row finds its accumulator.

| Side                   | Accumulation      | ns/row (SF0.1, 21 rounds) |
| ---------------------- | ----------------- | ------------------------: |
| `q1x` closed domain    | scalar            | 15.978                    |
| `q1x_open` open domain | scalar            | 16.005                    |
| difference             | hashing + probing | **+0.2%**                 |

Hashing costs essentially nothing at this cardinality (16 observed groups,
load factor 0.26, so about 1.3 probes per row).

The 15-20% wins reported in 0005 and 0006 came from **how the accumulator is
laid out** (`vec4`), not from the group domain being closed.

That changes the boundary claim: the generator is not limited to closed domains.
It is limited to *plans whose accumulator shape it can choose*, which is a much
weaker and more useful restriction.

## The honest caveat in this number

The comparison had to be fixed before it meant anything.

The first version compared `q1x_open` (hash, scalar accumulation) against
`q1x`'s **winner** (`vec4`), and reported hashing as *12.7% faster* -- a
strategy difference wearing a domain label.

The split now compares against `q1x` measured with the *same* accumulation
style, and the difference is 0.2%.

Recorded because the mistake is the default one: subtracting two numbers that
were produced by two different changes.

## Bugs this round exposed

| Bug                                | Symptom                                                                                     | Fix                                                                                                                                                |
| ---------------------------------- | ------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| open key columns skipped by layout | `codegen: open-domain key column missing from the layout`                                   | open keys are appended to the layout like closed ones; the kernel reads them                                                                       |
| canonical order disagreed          | kernel and reference had identical counts and sums but different `group` numbers            | open results are sorted by key and the row index becomes the group on both sides; closed results keep the declared index as both `key` and `group` |
| sentinel key                       | a packed key of 0 collided with the empty-slot marker                                       | packed 0 is remapped to `0xFFFFFFFF`, which a byte string cannot produce                                                                           |
| single-strategy plan ranked        | `q1x_open` has exactly one applicable strategy, so the margin compared two opt levels of it | diagnostic plans (probe and open-domain) are measured and never ranked                                                                             |

## Architecture / Flow

```text
row -> predicate conjunction
          |
          v
   pack 1..4 key bytes into u32        (open)      or      code0 + domain*code1  (closed)
          |                                                     |
          v                                                     v
   slot = key % 62 ; probe while occupied && different      slot = index
          |
          v
   accumulate into sums[slot][*] / counts[slot]
          |
          v
   finalize: merge (pipelined) or scan; result rows get a canonical key
```

## Code targets

| Path                                            | Role                                                                 |
| ----------------------------------------------- | -------------------------------------------------------------------- |
| `include/aigen.h`                               | open group keys, `AIGEN_STRATEGY_HASH_GROUP`, key in the result      |
| `include/aigen_kernel.h`                        | `keys[]` table in the ABI struct                                     |
| `src/aigen_plan.c`                              | open-domain validation, key packing, open reference, canonical order |
| `src/aigen_codegen.c`                           | `emit_key_pack`, `emit_loop_hash` (probe/insert/accumulate)          |
| `src/aigen_plans.c`                             | `q1x_open`, diagnostic classification                                |
| `scripts/auto_plan.py`                          | `domain_split`, matched-accumulation comparison                      |
| `docs/receipts/autobench-r14.json`, `-r15.json` | the rounds                                                           |

## Verification gates

| Gate                           | Proves                                                                                                              |
| ------------------------------ | ------------------------------------------------------------------------------------------------------------------- |
| `make test` / `make test-filc` | plan validation refusals (open key without the hash strategy, hash strategy on a closed key, table capacity bounds) |
| exactness                      | open kernel matches the open reference: same group keys, counts and sums, sorted canonically                        |
| r14 / r15                      | four query plans resolved; open plan reported as a diagnostic, never ranked                                         |
| domain split                   | the hashing delta is computed against matched accumulation, and says so                                             |

## Decision log

| Date       | Decision                                                                                                                                                                                                                                            |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-16 | Put the open-domain table in the ABI struct (62 slots) rather than allocating a heap table per run: it keeps the kernel's memory behaviour identical to the closed case, which is what makes the comparison about hashing and not about allocation. |
| 2026-12-16 | Treat the open-domain plan as diagnostic. There is no second strategy of the same shape to beat, so ranking it against anything is a category error.                                                                                                |
| 2026-12-16 | Fix the domain split to match accumulation style. Comparing hash-scalar against closed-vec4 measured the wrong variable and produced a *negative* overhead.                                                                                         |
| 2026-12-16 | The next gap is `hash_group_vec4`: give the hash path the vector accumulator, because otherwise its 0.2% deficit is not hashing but a missing optimisation.                                                                                         |
| 2026-12-16 | Claim less than before: the generator's advantage is accumulator layout plus plan knowledge, not "closed domains". The open-domain result makes the tool applicable to queries whose cardinality is unknown.                                        |
