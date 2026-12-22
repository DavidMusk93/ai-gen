---
id: "0098"
title: "Runtime-dispatched SIMD semi membership mask cuts full Q3 13-16%; match-block width 4/16 rejected"
status: done
priority: P1
area: [join, multi-table, semi-join, simd, dispatch, perf, grid, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Explore match-mask width and semi-membership lookup vectorization in one round; promote the measured SIMD host helper with a portable exact fallback while rejecting narrower/wider match blocks"
compat: "Adds plan.semi_filter_vec (requires semi_filter, sorted merge, build_mask, build_mask_fast and build_mask_vec) and host symbol aigen_semi_filter_mask32 published by bench, grid and kernel tests. The helper dispatches AVX512F+DQ gather on supported x86-64 hosts and falls back to an exact scalar loop; full Q3 single-thread admission enables it and the t4 suite candidate adds semivec. The temporary match_block width exploration was reverted; two-table Q3 promotion is unchanged."
---

# Runtime-dispatched SIMD semi membership mask cuts full Q3 13-16%; match-block width 4/16 rejected

## Summary

Round 0098 explored two independent full-Q3 bottlenecks in one batch:

1. **Match-run block width** (temporary plan dimension `match_block` 4/8/16,
   21-round semi-aware grid on SF1 t1): width 8 remains best. On top of the
   block8+matchmask winner (9.165 ms), width 4 is 9.683 ms (+5.65% slower) and
   width 16 is 9.259 ms (+1.03%); without the skip block, width 4 is
   10.462 ms vs 9.758 ms (+7.2%). Shorter blocks repeat the loop for runs over
   four rows and lower less efficiently, while wider blocks add wasted lanes;
   the temporary field, grid entries and tests were reverted and the receipt is
   archived as `diagnostic-match-block-negative-t1-sf1.json`.
2. **Semi membership lookup** (promoted): full-Q3 build mask scans 1.5M/3M
   orders and evaluates a random bitset lookup per row. A microbenchmark over
   the actual orders/customer data measures the scalar bitset scan at
   1.431/2.865 ms (SF1/SF2), while an AVX-512 gather loop processes eight 64-bit
   words per vector at 0.544/1.091 ms (2.6x faster); with a per-8-row call it
   is 1.108/2.232 ms. The kernel now calls one host helper per full 32-row
   build block via `plan.semi_filter_vec`; the helper is runtime-dispatched
   (AVX512F+DQ gather on supported x86-64, exact scalar fallback elsewhere) and
   published through `jitkit_add_host_symbol`.

Final 21-round semi-aware grids on the benchmark host (1% margin):

| Scenario       | baseline (0097) | semivec helper | change  | relMAD | auto_plan |
| -------------- | --------------: | -------------: | ------: | -----: | --------- |
| Q3 full SF1 t1 | 9.158 ms        | **7.760 ms**   | -15.27% | 0.004  | semivec   |
| Q3 full SF2 t1 | 19.810 ms       | **16.670 ms**  | -15.85% | 0.004  | semivec   |
| Q3 full SF1 t4 | 2.394 ms        | **2.072 ms**   | -13.45% | 0.013  | semivec   |
| Q3 full SF2 t4 | 5.126 ms        | **4.391 ms**   | -14.34% | 0.007  | semivec   |

All four grids are exact and eligible, and `auto_plan` carries the semivec
strategy for every format. Receipts and plans are archived in
`docs/receipts/join-fullq3-semi-vector-2026-12-19/`.

Refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-semi-vector-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 8.122 ms      | 49.445 ms    | 0.164254 | 6.09x   |
| Q3 full SF2 t1 | 16.806 ms     | 97.315 ms    | 0.172702 | 5.79x   |
| Q3 full SF1 t4 | 2.201 ms      | 20.595 ms    | 0.106886 | 9.36x   |
| Q3 full SF2 t4 | 4.473 ms      | 38.769 ms    | 0.115385 | 8.67x   |
| Q1 SF1         | 5.845 ms      | 248.208 ms   | 0.023547 | 42.5x   |
| Q1 SF2         | 11.640 ms     | 494.058 ms   | 0.023560 | 42.4x   |
| Q6 SF1         | 2.894 ms      | 23.920 ms    | 0.120973 | 8.27x   |
| Q6 SF2         | 5.776 ms      | 46.922 ms    | 0.123089 | 8.12x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`0532ccabeb09fbe74cef5d23d8060d6b967362bb80446ab6245f9714ba34ce80`, eight

wins, geometric mean 0.085628 (11.68x), worst 0.172702, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

The 0097 suite remains archived at
`docs/receipts/tpch-suite-fullq3-skip-block-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[0098 two orthogonal probes]
  |-- match_block 4/8/16: width8 9.165ms beats width4 9.683 (+5.65%) and width16 9.259 (+1.03%)
  |     -> rejected, temporary field/candidates reverted, receipt archived
  '-- semi lookup: scalar 1.431/2.865ms vs AVX512 gather inline 0.544/1.091ms
        |
[plan.semi_filter_vec: full 32-row build mask block calls host symbol
 aigen_semi_filter_mask32(keys, bits, key_min, key_count)]
        |
[runtime dispatch: AVX512F+DQ gather -> scalar fallback; exact range guard]
        |
[full Q3: t1 -15.27%/-15.85%, t4 -13.45%/-14.34%; two-table unchanged]
```

## Extensibility notes

- The SIMD membership helper is a separate host symbol behind one plan flag;
  future AVX2/AVX-512 variants or other predicate shapes can add implementations
  to the same dispatch table without changing the generated kernel ABI.
- The generated kernel keeps the existing scalar construction for non-vector
  build mask paths and bounded tail blocks; `semi_filter_vec` requires
  `semi_filter`, `sorted_merge`, `build_mask`, `build_mask_fast` and
  `build_mask_vec`, so incompatible plans fail validation rather than silently
  falling back.
- Grid, bench and kernel tests publish the symbol through the same
  `publish_runtime_symbols` hook already used for `memset`/`memcpy`, keeping
  jitkit's explicit symbol boundary.
- The rejected `match_block` exploration demonstrated the grid can vary match
  block width without changing the harness; if future probe distributions fit
  short runs differently, the dimension can be reintroduced as a plan/grid
  coordinate.

## Code and receipt targets

| Target                                                    | Change                                                                                         |
| --------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                                    | Add `semi_filter_vec` plan field and admission contract                                        |
| `include/aigen_join_codegen.h`                            | Declare `aigen_semi_filter_mask32` host helper                                                 |
| `src/aigen_join.c`                                        | Validate vector semi filter requirements                                                       |
| `src/aigen_join_codegen.c`                                | Add runtime-dispatched AVX512/scalar helper; emit helper call for full build-mask blocks       |
| `src/aigen_join_bench.c`, `src/aigen_join_grid.c`         | Publish helper symbol, enable full-Q3 admission, add grid dimension/telemetry and 2 candidates |
| `scripts/compare_q3.py`                                   | Echo `semi_filter_vec` into engine config and grid candidates                                  |
| `tests/test_join.c`, `tests/test_join_kernel.c`           | Validation refusal; 31 sorted-gate cases including semivec JIT and direct helper checks        |
| `docs/receipts/join-fullq3-semi-vector-2026-12-19/`       | Final grid receipts, plans and rejected match-block diagnostic receipt                         |
| `docs/receipts/tpch-suite-fullq3-semi-vector-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan                                   |
| `feedback/0098-semi-vector-filter.md`                     | This note                                                                                      |

## Verification gates

- `test_join`: 2 exact cases including vector semi validation refusal.
- Sorted gate: 31 exact cases including `sorted_merge_semi_vec` t1/parallel4,
  direct `aigen_semi_filter_mask32` mask/range/empty-domain checks, and the
  existing skip-block and blockpass paths.
- Final 21-round semi-aware grids: all exact/eligible, relMAD 0.004-0.013;
  semivec wins -15.27%/-15.85% t1 and -13.45%/-14.34% t4, auto_plan 4/4.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`, geomean
  0.085628 (11.68x), 8 wins, worst 0.172702, complete queries `[q1, q3, q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                                    | Decision                                                                                       |
| ------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------- |
| Match block width 4/16 loses 1.0-7.2% vs width 8                               | Reject match_block exploration; revert temporary field/candidates and archive negative receipt |
| AVX512 gather semi lookup is 2.6x faster in microbenchmark (1.431 -> 0.544 ms) | Promote runtime-dispatched helper behind `semi_filter_vec` with exact scalar fallback          |
| Grid block8+matchmask+semivec wins 13.45-15.85% with 4/4 auto_plan resolution  | Enable helper in full-Q3 t1 admission and t4 suite candidate; keep two-table Q3 unchanged      |
| Suite Q3 t1 ratios 0.1947/0.2062 -> 0.1643/0.1727                              | Refresh suite under new receipts directory; keep prior receipts archived                       |

## Remaining Unknowns

- AVX2-only hosts currently use the scalar fallback; an AVX2 gather variant
  could extend the dispatch table without ABI changes.
- The merge position chain and match loop remain the next probe-side limiters
  after the semi build mask and skip block were accelerated.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
