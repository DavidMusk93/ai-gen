---
id: "0097"
title: "Sorted-merge skip block: N=8 block stride wins 5-8% across full Q3 and makes match_mask pay at t4"
status: done
priority: P1
area: [join, multi-table, semi-join, perf, codegen, grid, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Explore skip-method shape, sorted block stride and the match_mask interaction in one round, then promote the measured sorted-merge skip block while keeping the design extensible as a plan dimension"
compat: "Adds plan.probe_skip_block (0 disabled, 2..64 rows) for sorted merge scalar skip; excludes skip_mask and requires sorted_merge. Grid grows from 73 to 81 candidates (block 4/8/16 across single-thread match/mask and parallel4 shapes, plus match_mask interaction). Full-Q3 single-thread admission enables the block at N=8; four-thread full Q3 candidate becomes sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8_c32_hoist. Two-table promotion is unchanged."
---

# Sorted-merge skip block: N=8 block stride wins 5-8% across full Q3 and makes match_mask pay at t4

## Summary

Round 0097 explored three orthogonal probe-skip levers before promoting the
measured winner:

1. **Skip-method survey** on the full-Q3 probe keys (microbenchmark over the
   actual orders/lineitem/customer data, pinned core, median of 31 reps):
   scalar skip is 6.126 ms SF1 / 12.770 ms SF2, while unroll4 (9.749 / 19.700),
   SSE4 (11.079 / 22.383), SSE8 (6.850 / 14.150), galloping (7.318 / 15.188),
   software prefetch (6.875 / 17.727), AVX2 (8.447 / 16.933) and AVX512
   (6.006 / 12.341) do not produce a promotable generic-target win. A single
   scalar compare is already close to the latency floor, and the vector/native
   route has target and codegen costs that earlier rounds rejected.
2. **Sorted block stride** (microbenchmark, same protocol): because the probe
   key is non-decreasing under sorted-merge admission, testing only the last
   key of an N-row block is enough to advance N rows. Block 8 is 5.500 /
   11.545 ms (10.2% / 9.6% below scalar in the sweep, 10-15% across repeats);
   block 4 is 5.656 / 11.738 ms, block 16 is 6.013 / 12.625 ms, hierarchical
   16+4 and 8+4 are slower, and a precomputed limit does not beat the simple
   bounds check. **N=8 is the shape winner.**
3. **Block x match_mask grid matrix** (21 paired rounds, 1% margin, semi-aware
   full-Q3 grid): the block loop is orthogonal to `match_mask`, and the new
   balance makes `match_mask` pay at four threads too. All candidates exact.

Final 21-round semi-aware grids on the benchmark host (1% margin):

| Scenario       | baseline (0095/0096) | block 4 + match | block 8 + match | block 16 + match | block 8, no match |
| -------------- | -------------------: | --------------: | --------------: | ---------------: | ----------------: |
| Q3 full SF1 t1 | 9.921 ms             | 9.425 ms        | **9.415 ms**    | 9.469 ms         | 9.769 ms          |
| Q3 full SF2 t1 | 21.062 ms            | 20.037 ms       | **19.761 ms**   | 19.933 ms        | 20.486 ms         |
| change vs base | -                    | -5.00% / -4.87% | -5.10% / -6.18% | -4.56% / -5.36%  | -1.53% / -2.73%   |

At four threads, `parallel4_buildmaskfast_vec` is the baseline; the block alone
wins 4.84% / 4.58%, and adding `match_mask` on the block-accelerated skip wins a
further 1.95% / 3.15%:

| Scenario       | parallel4 baseline | block 8 no match | block 8 + match | change vs base |
| -------------- | -----------------: | ---------------: | --------------: | -------------: |
| Q3 full SF1 t4 | 2.688 ms           | 2.558 ms         | **2.508 ms**    | -6.70%         |
| Q3 full SF2 t4 | 5.658 ms           | 5.399 ms         | **5.229 ms**    | -7.58%         |

Before the block loop, the single-thread skip was 61% of kernel time and the
four-thread arm was probe-bandwidth dominated; the block removes the serial
skip bottleneck enough that the branchless match compaction now

pays in the parallel arm as well. `auto_plan` resolves t1 SF2 and both t4
grids to `matchmask_blk8`.

On t1 SF1, block 4 and block 8 lead by 0.10%, below the 1% margin, and the
compile-CPU tie-break picks block 4; block 8 wins the SF2 grid by 1.38% over
block 4 and wins the microbenchmark, so the cross-scale promotion

uses N=8 consistently for both thread shapes. Receipts and plans are
archived in `docs/receipts/join-fullq3-skip-block-2026-12-19/`.

Refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-skip-block-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 9.722 ms      | 49.930 ms    | 0.194712 | 5.14x   |
| Q3 full SF2 t1 | 19.975 ms     | 96.891 ms    | 0.206162 | 4.85x   |
| Q3 full SF1 t4 | 2.579 ms      | 20.641 ms    | 0.124953 | 8.00x   |
| Q3 full SF2 t4 | 5.207 ms      | 38.352 ms    | 0.135764 | 7.37x   |
| Q1 SF1         | 5.843 ms      | 247.486 ms   | 0.023609 | 42.4x   |
| Q1 SF2         | 11.599 ms     | 490.081 ms   | 0.023667 | 42.3x   |
| Q6 SF1         | 2.805 ms      | 23.803 ms    | 0.117824 | 8.49x   |
| Q6 SF2         | 6.007 ms      | 46.698 ms    | 0.128638 | 7.77x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`fb46a9c0f074e2c482bd1aa70e281012079e25a7e5cfef3755de27a37e4ccff6`, eight

wins, geometric mean 0.093351 (10.71x), worst 0.206162, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

The 0096 suite remains archived at
`docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[one round, three skip levers]
  |-- method survey: scalar 6.13/12.77ms; unroll/SSE/gallop/prefetch/AVX2/AVX512 not promotable
  |-- sorted block microbench: block8 5.50/11.55ms beats block4, block16 and hierarchical
  '-- grid matrix: block 4/8/16 x match_mask x t1/t4 -> block8 + match_mask on both shapes
                         |
[plan.probe_skip_block: N-row last-key block check before the scalar skip]
  requires sorted_merge, excludes skip_mask, 0 disables, 2..64 configurable
                         |
[full-Q3 admission: t1 match_mask + block8; t4 parallel4 match_mask + block8]
                         |
[suite geomean 0.095822 -> 0.093351 (10.44x -> 10.71x)]
```

## Extensibility notes

- `probe_skip_block` is a plan/grid dimension rather than a hard-coded branch:
  any N from 2 to 64 can be tested through the same semi-aware grid, and future
  skip shapes (e.g. block size selected from probe density) fit the same
  validation and telemetry fields without changing the harness.
- Skip-method, stride and mask-policy were explored as separate axes in one
  round; the grid receipt records `probe_skip_block` and the benchmark/suite
  receipts echo it in `engine_config`.
- Two-table Q3 keeps its existing `skip_mask` promotion; the new scalar block
  excludes `skip_mask` by validation so the two protocols do not collide.

## Code and receipt targets

| Target                                                   | Change                                                                            |
| -------------------------------------------------------- | --------------------------------------------------------------------------------- |
| `include/aigen_join.h`                                   | Add `probe_skip_block` plan field with admission contract                         |
| `src/aigen_join.c`                                       | Validate block range, sorted-merge requirement and skip-mask exclusion            |
| `src/aigen_join_codegen.c`                               | Emit the sorted block-check loop before the scalar skip when enabled              |
| `src/aigen_join_grid.c`                                  | Add the grid dimension/mapping/telemetry and 8 block-matrix candidates (81 total) |
| `src/aigen_join_bench.c`                                 | Enable block N=8 in full-Q3 single-thread admission; expose telemetry             |
| `scripts/compare_q3.py`                                  | Echo `probe_skip_block` into `engine_config` and grid-candidate results           |
| `tests/test_join.c`, `tests/test_join_kernel.c`          | Validation refusals and exact sorted-gate variants (t1 and parallel4)             |
| `docs/receipts/join-fullq3-skip-block-2026-12-19/`       | Final grid receipts and auto-plan decisions for all four formats                  |
| `docs/receipts/tpch-suite-fullq3-skip-block-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan                      |
| `feedback/0097-sorted-merge-skip-block.md`               | This note                                                                         |

## Verification gates

- `test_join`: 2 exact cases including validation refusals for block size,
  sorted-merge requirement and skip-mask exclusion.
- Sorted gate: 28 exact cases including `sorted_merge_skip_block` and
  `sorted_merge_parallel4_skip_block`; Fil-C exercises the portable scalar path.
- Final 21-round semi-aware grids: all candidates exact, relMAD 0.002-0.026,
  block8 + match_mask wins t1 -5.10%/-6.18% and t4 -6.70%/-7.58%.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`,
  geomean 0.093351 (10.71x), 8 wins, complete queries `[q1, q3, q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                                        | Decision                                                                                    |
| ---------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------- |
| Unroll/SSE/gallop/prefetch/AVX2 slower than scalar; AVX512 only 2-6% in microbench | Reject method replacement; keep scalar skip as the base                                     |
| Exploiting sorted probe keys with last-key block check beats scalar 10-15%         | Promote configurable sorted block loop; block 8 wins over 4, 16 and hierarchical variants   |
| Block loop flips q3 full t4 match_mask from -1.4% to +2-3% win                     | Enable match_mask in the t4 full-Q3 candidate alongside block 8                             |
| t1 SF1 block4/block8 tie below 1% margin; SF2 picks block8 by 1.38%                | Promote consistent N=8 across scales and thread shapes; record tie in receipt plan          |
| Suite geomean 0.095822 -> 0.093351 (10.44x -> 10.71x)                              | Refresh suite under `tpch-suite-fullq3-skip-block-2026-12-19`; keep prior receipts archived |

## Remaining Unknowns

- The merge position chain remains the single-thread limiter; match mask now
  pays on both thread shapes, so the next probe-side lever must reduce match or
  load latency rather than skip comparisons.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
- Other semi predicate shapes (i32/f64) still use byte staging + SWAR packing.
- Parallel semi rebuild is marginal at 18-43 us; focus stays on probe/merge and
  wider query coverage.
