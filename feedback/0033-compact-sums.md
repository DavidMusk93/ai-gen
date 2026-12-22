---
id: "0033"
title: "Packing the aggregate stride is worth 13.4% at SF2 and nothing at SF1"
status: done
priority: P1
area: [join, layout, measurement]
created: 2026-12-17
updated: 2026-12-17
target_gain: "Cut the probe's hot stride to the aggregates the plan uses, so a bigger table stops costing cache and memory"
compat: "New aigen_join_sums_stride(plan) owns the stride; the kernel bakes it, every harness allocates with it. Gate covers compact=0/1 at 1/2/4 owners. Grid gains shared2/4_slots_compact."
---

## Summary

A Q3 group needs one sum.

The kernel was writing it at a stride of eight (`AIGEN_JOIN_MAX_AGGS`), so
each group occupied 64 bytes of aggregate slots it did not use and every
probe touched a line most of which was empty.

The stride is now the plan's aggregate count when `compact_sums` is set.

| Scale (21 rounds, cc) | shared4_slots            | shared4_slots_compact        | verdict                                             |
| --------------------- | -----------------------: | ---------------------------: | --------------------------------------------------- |
| SF1 (capacity 1M)     | 59.52 ms (relMAD 0.084)  | 62.60 ms (relMAD 0.133)      | unresolved: inside noise, one arm over threshold    |
| **SF2 (capacity 2M)** | 133.38 ms (relMAD 0.094) | **117.62 ms** (relMAD 0.069) | **13.4% faster**, auto_plan carries the compact arm |

SF2 tables drop from 134 MB of aggregate slots to 33 MB.

That is consistent with `feedback/0032`'s hypothesis (our arm grows faster
than the data because it competes with its own table) and explains why SF1
does not move: 67 MB -> 17 MB is noise against a working set that

still fits.

Paired DuckDB at SF2, threads=4, compact arm: 201.8 ms vs 370.1 ms, ratio **0.459**,
10/11 rounds favour us, relMAD 0.178 -- statistically the same as the 0.487 from
`feedback/0032`; the machine was slower in this round for both arms.

## The bug this change produced, and why it was silent

The grid's per-round reset cleared `capacity * AIGEN_JOIN_MAX_AGGS` doubles
while the candidate had allocated `capacity * sums_stride`.

With the compact stride that is a heap overrun past the buffer, and the
symptom was **every candidate reporting 0.000 ms and no receipt at all** --
the run looked like "nothing was measured" rather than "memory was

trampled".

| What the change needed             | What it got                                                             |
| ---------------------------------- | ----------------------------------------------------------------------- |
| one owner of the stride            | `aigen_join_sums_stride(plan)`, used by the kernel and every allocation |
| every reset to use that owner      | it did not: one `memset` still used the fixed maximum                   |
| a gate that would catch a mismatch | the gate could not: it was the *grid's* reset, not the kernel           |

The lesson recorded: when a layout constant becomes a plan field, the fixed constant
must not survive anywhere -- a stale `MAX_AGGS` is now an allocation-sized
disagreement, not a harmless leftover.

## Decision log

| Date       | Decision                                                                                                                                                             |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-17 | Keep the fixed stride as the default and make compact an explicit plan field: silently changing every existing measurement would invalidate the receipts that exist. |
| 2026-12-17 | Report SF1 as unresolved rather than "compact does not help": medians are within 5% and one arm is over the relMAD threshold.                                        |
| 2026-12-17 | Gate the compact layout in the same cases as the default (1/2/4 owners x compact 0/1), because the harness/kernel stride agreement is exactly what fails quietly.    |
| 2026-12-17 | Next: `vector_probe` (several probe rows per iteration with their slots resolved together) -- the memory-level parallelism the single lookahead cannot produce.      |
