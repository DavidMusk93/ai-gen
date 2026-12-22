---
id: "0093"
title: "Straight-line 32-lane semi mask filter for the full-Q3 build mask"
status: done
priority: P1
area: [join, multi-table, semi-join, codegen, perf, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Replace the ctz loop in the vector build-mask semi filter with straight-line 32-lane membership tests so independent bitset loads schedule without a loop-carried dependency"
compat: "Only plan.semi_filter=1 build_mask_vec path changes; two-table plans never execute it. Grid adds buildmaskfast_vec candidates; full Q3 selects buildmaskfast_vec at t1 and parallel4_buildmaskfast_vec at t4. Results and bitsets unchanged."
---

# Straight-line 32-lane semi mask filter

## Summary

Round 0092 selected the buildmaskfast sorted merge for full Q3 but kept the
scalar build-mask builder (`build_mask_vec=0`).

Testing the vector build-mask candidate with the old ctz semi-filter loop
was 11-17% slower than scalar.

Profiling the IR showed why: the semi filter was emitted as a loop with a
carried result phi and `ctz`-driven branch per set bit, which was slower
than the straight-line scalar lane checks despite testing fewer lanes.

The vector path now emits all 32 lane membership tests straight-line and
ANDs their mask with the vector predicate mask.

The independent bitset loads no longer sit behind a loop-carried dependency;
the predicate mask still discards lanes that failed the vector build
compare.

Two new grid candidates exercise this: `sorted_merge_buildmaskfast_vec_c32_hoist`
and its `parallel4` variant. Clean 21-round, 1% margin semi-aware grids:

| Scenario       | scalar buildmaskfast | vector straight-line | change | auto_plan       |
| -------------- | -------------------: | -------------------: | -----: | --------------- |
| Q3 full SF1 t1 | 10.823 ms            | 10.341 ms            | -4.45% | 1 of 1 resolved |
| Q3 full SF2 t1 | 23.035 ms            | 22.072 ms            | -4.18% | 1 of 1 resolved |
| Q3 full SF1 t4 | 2.801 ms             | 2.702 ms             | -3.54% | 1 of 1 resolved |
| Q3 full SF2 t4 | 5.860 ms             | 5.674 ms             | -3.17% | 1 of 1 resolved |

The previous blockpass arm (24.483 ms t1 SF2, 6.506 ms t4 SF2) is 10-15%
slower still. Sweep receipts are archived in
`docs/receipts/join-fullq3-semi-straight-2026-12-19/`.

Promotion: full-Q3 admission sets `build_mask_vec=1` on the buildmaskfast plan;
the two-table promotion stays blockpass. The suite runner selects
`sorted_merge_parallel4_buildmaskfast_vec_c32_hoist` at t4.

Refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-semi-straight-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 10.824 ms     | 49.912 ms    | 0.216860 | 4.61x   |
| Q3 full SF2 t1 | 22.228 ms     | 99.225 ms    | 0.224018 | 4.46x   |
| Q3 full SF1 t4 | 2.885 ms      | 20.710 ms    | 0.139325 | 7.18x   |
| Q3 full SF2 t4 | 5.798 ms      | 37.694 ms    | 0.153811 | 6.50x   |
| Q1 SF1         | 5.836 ms      | 247.600 ms   | 0.023572 | 42.4x   |
| Q1 SF2         | 11.608 ms     | 499.145 ms   | 0.023257 | 43.0x   |
| Q6 SF1         | 2.980 ms      | 24.052 ms    | 0.123883 | 8.07x   |
| Q6 SF2         | 5.844 ms      | 47.013 ms    | 0.124297 | 8.05x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`1b38e5292ea1e583d490fe3eb94b760fb81f00393f3f40f2f7859e1ce259e381`, eight

wins, geometric mean 0.098398 (10.16x), worst 0.224018, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

## Architecture / Flow

```text
graph: flat
[build block 32 rows]
   |-- predicate vector mask (two 16-lane compare masks)
   '-- straight-line 32 lane semi membership tests -> keep_mask
                         |
[mask = predicate_mask & keep_mask]
                         |
[existing ctz build loop and scalar merge]
                         |
[full Q3 selects buildmaskfast_vec; two-table path unchanged]
```

## Code targets

| Target                                                      | Change                                                                 |
| ----------------------------------------------------------- | ---------------------------------------------------------------------- |
| `src/aigen_join_codegen.c`                                  | `emit_semi_filter_mask` emits straight-line 32 lane tests, no ctz loop |
| `src/aigen_join_grid.c`                                     | Add buildmaskfast_vec single/parallel4 grid candidates (65 candidates) |
| `src/aigen_join_bench.c`                                    | Full-Q3 semi_filter admission enables `build_mask_vec`                 |
| `docs/receipts/join-fullq3-semi-straight-2026-12-19/`       | 21-round grid receipts and auto_plan decisions                         |
| `docs/receipts/tpch-suite-fullq3-semi-straight-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan           |
| `feedback/0093-semi-mask-straight-line.md`                  | This note                                                              |

## Verification gates

- Sorted gate: 26 exact cases including semi blockpass single/parallel4 after
  the straight-line filter change.
- Semi-aware strategy grids: 21 rounds, 1% margin, vec winner 1 of 1 resolved
  in all four scenarios, all candidates exact/eligible.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`,
  geomean 0.098398 (10.16x), 8 wins, complete queries `[q1, q3, q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                           | Decision                                                                           |
| --------------------------------------------------------------------- | ---------------------------------------------------------------------------------- |
| Old ctz semi loop made vector buildmask 11-17% slower than scalar     | Replace loop with straight-line 32-lane tests; loads schedule independently        |
| Straight-line vector buildmask wins 4.45%/4.18% t1 and 3.54%/3.17% t4 | Promote `build_mask_vec` for full Q3; keep two-table blockpass promotion unchanged |
| Suite geomean 0.099453 -> 0.098398 (10.05x -> 10.16x)                 | Refresh suite under new directory and archive 0092/0091/earlier receipts           |

## Remaining Unknowns

- Semi rebuild is still serial (~0.11/0.21 ms t1); parallel/fused rebuild is
  the next structural option for four-thread.
- The merge position chain remains the single-thread limiter from 0087.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
- The semi mask still performs one bitset load per build lane; fusing semi
  membership construction into the kernel could remove the separate phase.
