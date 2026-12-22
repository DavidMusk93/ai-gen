---
id: "0095"
title: "Full-Q3 merge-mask matrix: single-thread match_mask wins, parallel4 stays unmasked"
status: done
priority: P1
area: [join, multi-table, semi-join, grid, perf, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Explore an orthogonal matrix of probe-side mask compactions on top of the 0093 straight-line build mask, instead of one-off flag guesses"
compat: "Two-table promotion unchanged. The grid candidate matrix grows from 65 to 73 combinations (match_mask, skip_mask, match+skip, skip+wide for the straight-line buildmaskfast_vec core, single and parallel4); single-thread full Q3 admission enables match_mask, t4 keeps parallel4_buildmaskfast_vec_c32_hoist unmasked."
---

# Full-Q3 merge-mask matrix

## Summary

With the vector straight-line build mask selected in 0093, this round treated
the probe-side merge compactions as an extensible matrix over two independent
axes:

- thread shape: single-thread vs `parallel4`;
- merge mask policy on the `buildmaskfast_vec` core: `none`, `match_mask`,
  `skip_mask`, `match_mask+skip_mask`, `skip_mask+wide_skip`.

All eight combinations are now regular grid candidates (73 total); no kernel
code changes were needed for this axis, so future levers can be added as flags
or candidates and measured through the same semi-aware grid protocol.

Clean 21-round semi-aware grids (1% margin, sequential runs) on single-thread
SF1/SF2:

| Merge policy on buildmaskfast_vec | SF1 t1    | SF2 t1    | change vs none  |
| --------------------------------- | --------: | --------: | --------------: |
| none (0093 winner)                | 10.419 ms | 22.078 ms | baseline        |
| match_mask                        | 10.041 ms | 21.356 ms | -3.63% / -3.27% |
| skip_mask                         | 13.502 ms | 28.018 ms | +29.6% / +26.9% |
| match_mask + skip_mask            | 14.018 ms | 29.300 ms | +34.5% / +32.7% |
| skip_mask + wide_skip             | 11.174 ms | 23.425 ms | +7.2% / +6.1%   |

At four threads, a clean two-candidate comparison shows the opposite tradeoff:

| Candidate (parallel4)             | SF1 t4        | SF2 t4        |
| --------------------------------- | ------------: | ------------: |
| buildmaskfast_vec (no match mask) | 2.665 ms      | 5.735 ms      |
| buildmaskfast_vec + match_mask    | 2.703 ms      | 5.832 ms      |
| change                            | +1.40% slower | +1.69% slower |

`scripts/auto_plan.py` carries forward
`sorted_merge_buildmaskfast_vec_matchmask_c32_hoist` for t1 SF1/SF2 and
`sorted_merge_parallel4_buildmaskfast_vec_c32_hoist` for t4 SF1/SF2.

The mechanism is consistent with the shape: single-thread full Q3 is bound
by the scalar match loop, so 8-lane match compaction pays 3.3-3.6%; four
workers make probe bandwidth dominate, where the extra compaction does

not pay; `skip_mask` variants lose heavily because full Q3 has sparse build
groups and large skip gaps, so the 8/16-lane skip loop overhead outweighs
the avoided scalar comparisons.

Promotion: full-Q3 single-thread admission enables `match_mask=1`; t4 suite
candidate remains `sorted_merge_parallel4_buildmaskfast_vec_c32_hoist`
(unmasked). Two-table Q3 promotion is unchanged.

Receipts and auto-plan decisions are archived in
`docs/receipts/join-fullq3-mask-matrix-2026-12-19/`.

Refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-mask-matrix-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 10.448 ms     | 50.266 ms    | 0.207845 | 4.81x   |
| Q3 full SF2 t1 | 23.406 ms     | 106.141 ms   | 0.220513 | 4.53x   |
| Q3 full SF1 t4 | 2.865 ms      | 20.953 ms    | 0.136746 | 7.31x   |
| Q3 full SF2 t4 | 5.815 ms      | 38.314 ms    | 0.151784 | 6.59x   |
| Q1 SF1         | 5.857 ms      | 246.550 ms   | 0.023754 | 42.1x   |
| Q1 SF2         | 11.605 ms     | 492.454 ms   | 0.023566 | 42.4x   |
| Q6 SF1         | 2.883 ms      | 24.126 ms    | 0.119488 | 8.37x   |
| Q6 SF2         | 5.851 ms      | 47.346 ms    | 0.123586 | 8.09x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`2bfa05ded07bc5a2a8817065dd3ecf0f7604076818a8d25151d511ca685a2b10`, eight

wins, geometric mean 0.097041 (10.30x), worst 0.220513, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

The 0093 suite remains archived at
`docs/receipts/tpch-suite-fullq3-semi-straight-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[full-Q3 candidate matrix: thread shape x merge mask policy]
  t1: none | match | skip | match+skip | skip+wide  -> match wins by 3.3-3.6%
  t4: none | match                                  -> none wins by 1.4-1.7%
   '
[per-thread-shape admission: t1 match_mask=1; t4 parallel4_buildmaskfast_vec]
   '
[suite geomean 0.098398 -> 0.097041 (10.16x -> 10.30x)]
```

## Extensibility notes

- The grid's `GridSpec` flags are the matrix coordinates; adding a future lever
  means adding one flag/candidate pair (single + parallel4), not a new harness.
- Thread-shape policy is explicit in the bench admission (t1) and the suite
  candidate selection (t4); other shapes can pick their own winner per thread
  count without changing the measurement protocol.
- The same semi-aware grid times the semi phase and kernel together for every
  combination, so per-shape winners are directly comparable and reproducible.

## Code and receipt targets

| Target                                                    | Change                                                       |
| --------------------------------------------------------- | ------------------------------------------------------------ |
| `src/aigen_join_bench.c`                                  | Single-thread full-Q3 admission enables `match_mask=1`       |
| `src/aigen_join_grid.c`                                   | Add eight mask-matrix candidates (73 candidates total)       |
| `docs/receipts/join-fullq3-mask-matrix-2026-12-19/`       | Grid receipts and auto_plan decisions for the matrix         |
| `docs/receipts/tpch-suite-fullq3-mask-matrix-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan |
| `feedback/0095-full-q3-mask-matrix.md`                    | This note                                                    |

## Verification gates

- Semi-aware grids: 21 rounds, 1% margin; t1 5-candidate matrix clean
  (relMAD 0.002-0.004) and t4 clean 2-candidate comparisons; all receipts exact.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`,
  geomean 0.097041 (10.30x), 8 wins, complete queries `[q1, q3, q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                   | Decision                                                                                       |
| ------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| match_mask wins 3.63%/3.27% at t1 but loses 1.40%/1.69% at t4 | Split policy by thread shape: enable match_mask only in single-thread full-Q3 admission        |
| skip_mask and skip variants lose 7-35% at t1                  | Reject skip-mask family for full Q3; keep entries in the grid as documented matrix coordinates |
| t4 host noise produced ineligible 5-candidate runs            | Rerun clean two-candidate comparisons; both SF1/SF2 show unmasked parallel4 winner             |
| Suite geomean 0.098398 -> 0.097041 (10.16x -> 10.30x)         | Refresh suite under new directory; archive 0093 and earlier receipts                           |

## Remaining Unknowns

- Semi rebuild is still serial (~0.11/0.21 ms t1); parallel/fused rebuild is
  the next structural option for four-thread.
- The merge position chain remains the single-thread limiter from 0087.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
- Matrix axes not yet explored: semi membership representation (bitset vs byte
  domain table), fused semi-membership construction inside the kernel, and
  parallel semi rebuild inside existing worker threads.
