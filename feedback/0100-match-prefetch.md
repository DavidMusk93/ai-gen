---
id: "0100"
title: "Prefetch probe predicate at stopped skip block wins t1 2.4-2.5%; direct binary handoff rejected"
status: done
priority: P1
area: [join, multi-table, prefetch, skip-block, match, codegen, grid, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Explore match-loop latency and skip-to-match handoff in one batch: prefetch the probe predicate columns before the binary tail, reject direct skip handoff and scalar-predicate match variants, promote only the measured per-thread-shape win"
compat: "Adds plan.match_prefetch (requires probe_skip_binary) and prefetches probe predicate columns at the stopped skip block start/end before the binary tail. Full-Q3 single-thread admission enables it; four-thread suite candidate stays sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8bin_semivec_c32_hoist without prefetch. The temporary direct-handoff field/CFG was reverted; two-table Q3 promotion is unchanged."
---

# Prefetch probe predicate at stopped skip block wins t1 2.4-2.5%; direct binary handoff rejected

## Summary

Round 0100 explored match-loop memory latency and the skip-to-match handoff in
one batch:

1. **Match-loop variant microbench** (real SF1/SF2 data, precomputed group
   starts, 31 reps): current 8-lane key + vector predicate mask is fastest
   (1.867/5.855 ms), ahead of 8-lane key + scalar predicate (3.571/8.871 ms)
   and scalar match (2.852/7.219 ms), so the vector match compaction stays.
2. **Probe predicate prefetch** (promoted for single-thread): when the skip
   block stops before the binary search, emit `llvm.prefetch` for each probe
   predicate column at the stopped block's first and last rows. This hides the
   predicate-column load latency behind the binary tail and group init. Final
   21-round semi-aware grids (baseline = 0099 blk8bin+semivec):

| Scenario       | baseline (no prefetch) | match_prefetch | change | relMAD      |
| -------------- | ---------------------: | -------------: | -----: | ----------: |
| Q3 full SF1 t1 | 7.238 ms               | **7.064 ms**   | -2.40% | 0.005       |
| Q3 full SF2 t1 | 15.579 ms              | **15.190 ms**  | -2.50% | 0.003       |
| Q3 full SF1 t4 | 1.967 ms               | 1.961 ms       | -0.29% | 0.005/0.007 |
| Q3 full SF2 t4 | 4.223 ms               | 4.272 ms       | +1.16% | 0.005/0.022 |

`auto_plan` resolves both single-thread grids to prefetch; at four threads
SF2 resolves to the unprefetched baseline and SF1 is a 0.29% sub-margin tie
broken by compile CPU.

The thread-shape policy keeps prefetch only in the single-thread admission;
extra parallel prefetch traffic does not pay at four threads.

Receipts and plans are archived in
`docs/receipts/join-fullq3-match-prefetch-2026-12-19/`.

3. **Direct binary handoff** (rejected, reverted): branching the binary-tail
   result directly into the group-init/match stage and removing the scalar
   skip bounds/key check was slower in both four-thread grids (SF1 2.168 vs
   1.941 ms +11.7%, SF2 4.608 vs 4.156 ms +10.9%) and slower at t1 alone
   (7.225 vs 7.107 ms +1.66%; SF2 15.540 vs 15.326 ms +1.40%). Combined with
   prefetch it tied prefetch alone (6.997/14.982 vs 7.001/14.975 ms). The
   temporary direct field, phi merge and grid candidates were reverted; the
   exploratory four-candidate grid is archived as
   `diagnostic-direct-skip-t1-sf1.json`.

Refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-match-prefetch-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 7.354 ms      | 50.970 ms    | 0.144291 | 6.93x   |
| Q3 full SF2 t1 | 15.227 ms     | 98.397 ms    | 0.154747 | 6.46x   |
| Q3 full SF1 t4 | 2.135 ms      | 21.783 ms    | 0.098027 | 10.20x  |
| Q3 full SF2 t4 | 4.286 ms      | 37.940 ms    | 0.112974 | 8.85x   |
| Q1 SF1         | 5.859 ms      | 250.223 ms   | 0.023414 | 42.7x   |
| Q1 SF2         | 11.633 ms     | 493.479 ms   | 0.023574 | 42.4x   |
| Q6 SF1         | 2.827 ms      | 23.617 ms    | 0.119683 | 8.36x   |
| Q6 SF2         | 5.813 ms      | 46.796 ms    | 0.124225 | 8.05x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`246635f93f57c52661cc83bd4b899cdfc7849cadb9a775fac8687144d8d7d3cf`, eight

wins, geometric mean 0.081925 (12.21x), worst 0.154747, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

The 0099 suite remains archived at
`docs/receipts/tpch-suite-fullq3-binary-skip-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[0100 match / handoff probes]
  |-- match microbench: vec8 1.87/5.86ms beats scalar_pred 3.57/8.87ms and scalar 2.85/7.22ms
  |-- match_prefetch: t1 -2.40%/-2.50%, t4 -0.29%/+1.16% -> enable t1 only
  '-- direct binary handoff: t1 +1.4-1.7%, t4 +10.9-11.7% -> rejected & reverted
        |
[plan.match_prefetch (requires probe_skip_binary): llvm.prefetch probe predicates at stopped block endpoints]
        |
[t1 admission prefetches; t4 suite candidate remains unprefetched blk8bin+semivec]
        |
[complete-Q3 suite: 8 scenarios, 0 unresolved, matches_tree at digest 246635f9]
```

## Extensibility notes

- `match_prefetch` is a separate plan/grid coordinate gated on
  `probe_skip_binary`; the prefetch helper walks all declared probe predicate
  columns with their real element sizes, so future plans with multiple probe
  predicates or f64 predicates prefetch them without changing the skip block.
- The prefetch is emitted at the stopped skip block before the binary search,
  not in the block-advance loop, so only one block's predicate lines are
  warmed per group; four-thread plans keep the unprefetched candidate to avoid
  extra parallel memory traffic.
- The direct-handoff experiment showed the scalar exit checks are cheap compared
  with the CFG/branch layout change; the p-init merge and direct flag are
  removed rather than kept as dead configuration.

## Code and receipt targets

| Target                                                       | Change                                                                                    |
| ------------------------------------------------------------ | ----------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                                       | Add `match_prefetch` plan field requiring `probe_skip_binary`                             |
| `src/aigen_join.c`                                           | Validate match prefetch requires binary probe skip tail                                   |
| `src/aigen_join_codegen.c`                                   | Add predicate-column prefetch helper and emit it at stopped skip block before binary tail |
| `src/aigen_join_bench.c`                                     | Enable match prefetch in full-Q3 single-thread admission; expose telemetry                |
| `src/aigen_join_grid.c`                                      | Add grid dimension/telemetry and two single/parallel4 prefetch candidates (89 total)      |
| `scripts/compare_q3.py`                                      | Echo `match_prefetch` into engine config and grid-candidate results                       |
| `tests/test_join.c`, `tests/test_join_kernel.c`              | Prefetch validation refusal; 35 sorted-gate cases including prefetch t1/parallel4         |
| `docs/receipts/join-fullq3-match-prefetch-2026-12-19/`       | Final grid receipts, plans and rejected direct-skip exploratory grid                      |
| `docs/receipts/tpch-suite-fullq3-match-prefetch-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan                              |
| `feedback/0100-match-prefetch.md`                            | This note                                                                                 |

## Verification gates

- `test_join`: 2 exact cases including match-prefetch requirement refusal.
- Sorted gate: 35 exact cases including `sorted_merge_match_prefetch` and
  `sorted_merge_parallel4_match_prefetch`.
- Final 21-round semi-aware grids: all exact/eligible except one noisy t4 SF2
  rerun; t1 prefetch wins -2.40%/-2.50%, t4 unchanged per thread-shape policy.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`, geomean
  0.081925 (12.21x), 8 wins, worst 0.154747, complete queries `[q1, q3, q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                        | Decision                                                                                        |
| ------------------------------------------------------------------ | ----------------------------------------------------------------------------------------------- |
| Vec8 match remains fastest in microbench                           | Keep vector key+predicate match compaction                                                      |
| Prefetch wins t1 2.4-2.5% but loses t4 SF2 1.16% while SF1 is flat | Split policy: enable match_prefetch only in single-thread admission                             |
| Direct binary handoff loses 1.4-11.7% and combined ties prefetch   | Reject direct handoff; revert field/CFG/grid candidates and archive exploratory receipt         |
| Suite geomean 0.082881 -> 0.081925 (12.07x -> 12.21x)              | Refresh suite under `tpch-suite-fullq3-match-prefetch-2026-12-19`; keep prior receipts archived |

## Remaining Unknowns

- Merge position chain and match latency remain the single-thread next targets.
- AVX2-only hosts still use scalar fallback for the semi membership helper.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
