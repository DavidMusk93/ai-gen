---
id: "0085"
title: "Dense sorted-merge output no-clear protocol: Q3 t4 7.31 to 3.49 ms and suite 11.43x"
status: done
priority: P1
area: [join, measurement, protocol, perf, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Stop charging dense sorted-merge kernels for a capacity-wide single-threaded output clear that the write-only prefix never needs, and evaluate kernel candidates on the resulting kernel-only timing"
compat: "Hash-table arms keep clear_on_count=0 and their one-clear protocol unchanged; dense sorted-merge arms write groups_seen for every partition, the harness prefills outputs with garbage to gate overwrite, and reads the written prefix. Existing dense kernel output bytes and answers are unchanged."
---

# Dense sorted-merge output no-clear protocol

## Summary

The 0084 model left the SF1 Q3 t4 grid at 7.311 ms against 15.297 ms at t1,
only about 2.1x speedup on four pinned cores.

Attribution found the timed grid and bench loops cleared the whole capacity
arrays with single-threaded `memset` before every timed sample.

For SF1 t4 that is 2M slots: 8 MB keys, 8 MB counts and 32 MB sums, about 48
MB; a perf memset reference measured about 16.9 GB/s (2.8 ms before cache
effects).

The dense sorted-merge kernel overwrites keys, carried, sums and counts for
every emitted group in `[0, groups_seen)` and never reads prior output.

Output trailing capacity is not part of the result and does not need
zeroing.

The kernel now stores `io->groups_seen` for every partition, not only single
partition, so each worker exposes its dense written prefix.

Grid and bench prefill all output arrays with garbage (`0x5A`) before the
untimed exactness call and collect dense results from the per-partition
`groups_seen` prefix, which gates that the kernel is write-only and

overwrites every field it emits. Timed grid and bench rounds skip capacity
clear for sorted-merge arms; hash-table arms retain their existing clear
protocol. Grid receipts state both protocols explicitly.

With this dense protocol, the four 21-round grids (1% margin, all arms
exact/eligible) resolve every plan and carry the existing blockpass arm: SF1
t1 13.386 ms (lead 6.77%), SF2 t1 27.053 ms (7.75%), SF1 t4 3.493 ms

(7.93%), SF2 t4 6.989 ms (9.92%).

The suite geometric mean drops from 0.112282 (8.91x) to 0.087523 (11.43x),
eight wins, zero unresolved, worst 0.189340, with source digest
`b59161a3b7371c5eec368446d396d3af900fecf7ff8ef2d6c9cd5fca94243c44` and

`matches_tree: true`. Q3 suite times are 13.641 ms SF1 and 27.251 ms SF2 at
t1, and 3.552 ms SF1 and 7.038 ms SF2 at t4. Claim remains
`bounded-specialized-suite` and `general_sota=false`.

## Kernel candidates tested in this round

Before the protocol result, a fresh blockpass perf sample (38.8M cycles,
56.6M instructions, 6.62M branches, 292k branch misses, 1.66M L1 misses,
13.7k LLC misses) split cycles into skip 41.9%, fused predicate 20.5%,

flush 12.6%, record 4.6%, fallback 7.5%, build mask bit 5.0% and init 3.4%.
Candidate kernel changes were measured on the same SF1 diagnostic and then
through paired grids where noted:

| Candidate                                      | Measurement                                                  | Decision                                   |
| ---------------------------------------------- | ------------------------------------------------------------ | ------------------------------------------ |
| probe predicate prefetch at next scan row      | alternating median +1.80% (two-line +2.58%)                  | reject: address work exceeds latency saved |
| direct >= skip compare with sentinel ctz       | alternating median +0.19%                                    | reject: same chain length                  |
| flush entry register accumulation and popcount | alternating median +0.70%                                    | reject: extra live state/spills            |
| 16-row key and predicate block cache           | alternating median +9.1%; instructions 81.9M, branches 11.1M | reject: control-flow overhead dominates    |
| 64-row aligned predicate mask cache            | perf cycles +13%, instructions 64.7M                         | reject: miss block and check branches      |
| fused run length via ctz on equality mask      | alternating median -0.88%                                    | sub-margin reject                          |
| flat skip loop (one remaining check)           | paired grid t1 SF1 -0.77% (13.386 -> 13.571 ms); t4 +0.42%   | unresolved/reject: t4 regression           |
| early probe predicate mask before init         | paired grid t1 SF1 -1.37%; t4 +1.68%                         | unresolved/reject: t4 regression           |
| fused packed match_end and pass mask           | diagnostic 17.85 vs 14.22 ms (+25%)                          | reject: spills and exposed load path       |

The flat/early grid arms were tested in a seven/eight-arm grid alongside the
four blockpass baselines and rejected; the final repository grid keeps the
original four-arm candidate set.

The protocol change improves all candidates, so the winning blockpass
strategy and suite arms are unchanged.

## Architecture / Flow

```text
graph: flat
[dense sorted merge: every partition writes keys/carried/sums/count[0..groups_seen)]
                         |
[groups_seen written for partition_count >= 1]
                         |
[grid/bench exactness: garbage 0x5A prefill -> run -> read groups_seen prefix]
                         |
[assert exact match against hash reference]
                         |
[timed rounds: dense arms skip capacity clear; hash arms keep one-clear protocol]
```

## Code targets

| Target                                         | Change                                                                                                                                                                   |
| ---------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `src/aigen_join_codegen.c`                     | Store `groups_seen` unconditionally in skipped and done paths so parallel workers expose dense counts                                                                    |
| `src/aigen_join_grid.c`                        | Garbage-prefill dense outputs in exactness, collect per-partition `groups_seen` prefixes, skip output clear for sorted-merge timed rounds, update receipt clear protocol |
| `src/aigen_join_bench.c`                       | Garbage-prefill dense outputs before exactness, read dense prefix by `groups_seen`, skip output clear in timed and runtime-filter-off loops for sorted-merge plans       |
| `tests/test_join_kernel.c`                     | Existing sorted gate 21 exact cases covers single and parallel4 dense outputs and groups_seen writes                                                                     |
| `docs/receipts/join-architecture-2026-12-19/`  | `grid-noclear-*.json` and `plan-noclear-*.json` for all four scenarios                                                                                                   |
| `docs/receipts/tpch-suite-noclear-2026-12-19/` | Refreshed eight-scenario suite receipts, manifest and suite auto-plan                                                                                                    |
| `feedback/0085-dense-output-no-clear.md`       | This note                                                                                                                                                                |

## Verification gates

- `AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel`: 21 exact cases,
  1,501 groups each, including blockpass single/parallel4.
- Direct SF1 bench with garbage-prefilled outputs: 726,663 groups,
  `mismatched_groups: 0`, kernel median 13.55 ms.
- Four paired 21-round grids: all exact/eligible, four of four resolved, leads
  6.77%/7.75%/7.93%/9.92%, blockpass carried.
- Final suite: geometric mean 0.087523 (11.43x), eight wins, zero unresolved,
  `matches_tree: true`, worst 0.189340; Q3 top-10 checked against DuckDB for
  all four Q3 scenarios.
- Full repository gates rerun on the final source digest before merge.

## Decision log

| Observation                                                                    | Decision                                                                                         |
| ------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------ |
| SF1 t4 grid 7.311 ms vs t1 15.297 ms despite four workers                      | Measure clear and kernel separately; t4 single-thread capacity clear was about half of grid time |
| Dense sorted merge writes all group fields from index 0 and never reads output | Use per-partition groups_seen prefix as the dense result contract; no capacity clear needed      |
| Garbage-prefilled exactness matches reference with zero mismatches             | Gate write-only dense output and keep hash clear protocol untouched                              |
| Four grids resolved with blockpass at 6.77%-9.92% lead                         | Keep existing kernel strategy; suite improves to 11.43x from protocol correction                 |
| Nine kernel candidates fail margin or regress t4                               | Reject kernel candidates this round; document model and next structural options                  |

## Remaining Unknowns

- Perf sample after this round still has skip 41.9%, fused predicate 20.5% and
  flush 12.6%; reducing those needs a structural change that beats both t1 and
  t4, not a branch/cache micro-optimization.
- The dense protocol now reads per-partition `groups_seen`; multi-table Q3 with
  customer semi-join and new query shapes remain future coverage work.

## Follow-up: block bulk init and local plateau (round 0086)

A follow-up tried to remove per-group output initialization from the hot
loop by pre-initializing each 32-row build block in its mask block:
compress-store 16 keys with `vpcompressd`, compress-store four 8-row chunks

of packed carried pairs with `vpcompressq`, zero counts with masked vector
stores, and zero sums with an inline masked-store loop.

The dense contract let this run before the match loop (tail blocks kept a
small scalar pre-init loop) and exactness remained zero mismatches, but
performance regressed:

- Full bulk init: instructions 57.2M to 51.0M (minus 11%), cycles about 39.0M
  to 42.1M (plus 8%), paired SF1 kernel median 13.90 to 14.75 ms (plus 6.1%),
  branches plus 0.24M and branch misses plus 37k.
- Replacing the two `llvm.memset` calls with masked stores removed the call
  branches, yet cycles stayed at 42.1M; the memory-form compress stores and
  masked stores serialize the block prologue and lose OoO overlap with probe
  work.
- Keeping carried pairs in the per-group init (bulk keys/sums/counts only) was
  still 14.40 vs 13.88 ms (plus 3.8%); the two key compress stores alone do not
  pay for losing the scalar init schedule.
- Disabling pointer hoisting was 14.51 vs 13.94 ms (plus 4.4%), confirming the
  hoisted stack pointer reloads are cheaper than repeatedly walking `io`.

The bulk-init candidate and branch were reverted. The dense no-clear
protocol and its receipts remain unchanged.

This supports moving to a new pit instead of more init/branch
micro-transformations: a selectivity and cardinality shape sweep (high probe
pass rate and sparse/clustered build keys) and a broader multi-table or new

query shape to find where the sorted-merge assumptions actually break.
