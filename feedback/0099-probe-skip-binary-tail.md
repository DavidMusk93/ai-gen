---
id: "0099"
title: "Branchless binary tail inside the probe skip block cuts full Q3 4-8%; vector tails rejected"
status: done
priority: P1
area: [join, multi-table, skip-block, branchless, codegen, grid, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Explore skip tail lowering after the block8 skip block (branchless binary vs SSE/AVX vector tails, block widths 4/8/16) in one batch and promote the measured kernel win while keeping tail policy an explicit plan dimension"
compat: "Adds plan.probe_skip_binary requiring probe_skip_block to be a power of two in 2..64; sorted_merge and the skip_mask exclusion are inherited from probe_skip_block. Grid grows from 83 to 87 candidates (blk4bin/blk8bin for t1 and parallel4 with semivec). Full-Q3 single-thread admission enables block8 + binary tail; four-thread suite candidate becomes sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8bin_semivec_c32_hoist. Two-table Q3 promotion is unchanged."
---

# Branchless binary tail inside the probe skip block cuts full Q3 4-8%; vector tails rejected

## Summary

Round 0099 explored the stop condition of the sorted-merge probe skip block.

Before this round, once the block loop stopped on a full block whose last
key was `>= build key`, the kernel fell back to a scalar row loop until the
first key `>= build key`; that tail loop costs a mispredicted exit

branch per build group. Three tail shapes were compared in one batch on the
actual orders / lineitem / customer data:

1. **Branchless binary tail** (promoted): binary-search the stopped block with
   branchless selects (`block/2`, ..., 1) instead of scanning rows. Microbench
   medians (31 reps, SF1/SF2): scalar block8 5.400/11.285 ms; block4 binary
   tail 4.722/10.001 ms; block8 binary tail 4.716/10.012 ms; block16 binary
   tail 5.108/10.789 ms. Block widths 4 and 8 are within 0.1% in the
   microbench; block8 is clearly best inside the kernel.
2. **SSE/AVX vector tail** (rejected): a single 4-lane SSE compare/popcount
   tail measured 5.368/11.237 ms; the AVX2 8-lane variant is not available to
   the generic x86-64 JIT target. Both are slower than branchless selects.
3. **Kernel grid matrix** (21 paired rounds, 1% margin, semi-aware full Q3,
   all exact/eligible, relMAD 0.002-0.010):

| Scenario       | baseline (0098 semivec) | blk4bin + semivec | blk8bin + semivec | change blk8bin |
| -------------- | ----------------------: | ----------------: | ----------------: | -------------: |
| Q3 full SF1 t1 | 7.858 ms                | 7.944 ms          | **7.204 ms**      | -8.32%         |
| Q3 full SF2 t1 | 16.649 ms               | 17.049 ms         | **15.445 ms**     | -7.23%         |
| Q3 full SF1 t4 | 2.048 ms                | 1.969 ms          | **1.948 ms**      | -4.88%         |
| Q3 full SF2 t4 | 4.373 ms                | 4.224 ms          | **4.202 ms**      | -3.91%         |

`auto_plan` resolves t1 SF1/SF2 and t4 SF1 to blk8bin; t4 SF2 is a
sub-margin tie between blk8bin (4.202 ms) and blk4bin (4.224 ms), broken by
compile CPU to blk4bin.

The promotion uses block8 + binary consistently for both thread shapes
because it has the best median in all four formats and resolves three of
four plans; the tie is kept in the receipt plan.

Receipts and plans are archived in
`docs/receipts/join-fullq3-binary-skip-2026-12-19/`.

Refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-binary-skip-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 7.526 ms      | 50.448 ms    | 0.149179 | 6.70x   |
| Q3 full SF2 t1 | 15.626 ms     | 98.179 ms    | 0.159155 | 6.28x   |
| Q3 full SF1 t4 | 2.106 ms      | 20.868 ms    | 0.100922 | 9.91x   |
| Q3 full SF2 t4 | 4.283 ms      | 37.871 ms    | 0.113085 | 8.84x   |
| Q1 SF1         | 5.846 ms      | 247.430 ms   | 0.023625 | 42.3x   |
| Q1 SF2         | 11.650 ms     | 496.990 ms   | 0.023441 | 42.7x   |
| Q6 SF1         | 2.852 ms      | 23.766 ms    | 0.120009 | 8.33x   |
| Q6 SF2         | 5.711 ms      | 46.189 ms    | 0.123636 | 8.09x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`d365dc54a1c6e86db6933ad78abf98568d19cdd989a33caffade2526f20529ae`, eight

wins, geometric mean 0.082881 (12.07x), worst 0.159155, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

The 0098 suite remains archived at
`docs/receipts/tpch-suite-fullq3-semi-vector-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[0099 skip-tail probes]
  |-- branchless binary tail: blk4bin 4.72/10.00ms, blk8bin 4.72/10.01ms vs blk8 5.40/11.29ms
  |-- SSE/AVX vector tail: blk4vtail 5.37/11.24ms -> rejected (slower)
  '-- kernel grid: blk8bin wins all four medians; blk4bin slower at t1, near-tie at t4
        |
[plan.probe_skip_binary: when full skip block stops with last>=key,
 branchless select binary search block/2..1 to first >= key, then match]
        |
[requires probe_skip_block power-of-two 2..64; scalar fallback for <block tail]
        |
[full Q3: t1 -8.32%/-7.23%, t4 -4.88%/-3.91%]
```

## Extensibility notes

- `probe_skip_binary` is a separate grid/plan coordinate from
  `probe_skip_block`: the block width and the tail search policy can be
  measured independently, and future tail strategies (e.g. SIMD compare tails
  on native targets) can be added without changing the skip block loop.
- The binary tail is emitted as unrolled branchless LLVM `select` steps sized
  from `probe_skip_block` (power-of-two validation), so arbitrary widths 2..64
  work when requested through the grid/plan.
- Sorted-merge dominance and bounds invariants are preserved: the full block's
  last key is known `>= key`, so the binary search returns the first key
  `>= key` inside `[p, p+block)`; blocks shorter than `probe_skip_block` at the
  end of the probe range still take the scalar tail. `skip_mask` exclusion and
  `skip_mask` two-table Q3 promotion are untouched.

## Code and receipt targets

| Target                                                    | Change                                                                                 |
| --------------------------------------------------------- | -------------------------------------------------------------------------------------- |
| `include/aigen_join.h`                                    | Add `probe_skip_binary` plan field with power-of-two contract                          |
| `src/aigen_join.c`                                        | Validate binary tail requires power-of-two probe skip block >= 2                       |
| `src/aigen_join_codegen.c`                                | Emit branchless binary-search tail inside the stopped skip block before the match loop |
| `src/aigen_join_bench.c`                                  | Enable block8 binary in full-Q3 single-thread admission; expose telemetry              |
| `src/aigen_join_grid.c`                                   | Add grid dimension/telemetry and four blk4bin/blk8bin semivec candidates (87 total)    |
| `scripts/compare_q3.py`                                   | Echo `probe_skip_binary` into engine config and grid-candidate results                 |
| `tests/test_join.c`, `tests/test_join_kernel.c`           | Validation refusals; 33 exact sorted-gate cases including binary t1/parallel4          |
| `docs/receipts/join-fullq3-binary-skip-2026-12-19/`       | Final grid receipts and plans for all four formats                                     |
| `docs/receipts/tpch-suite-fullq3-binary-skip-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan                           |
| `feedback/0099-probe-skip-binary-tail.md`                 | This note                                                                              |

## Verification gates

- `test_join`: 2 exact cases including binary-tail power-of-two and non-empty
  block refusals.
- Sorted gate: 33 exact cases including `sorted_merge_skip_binary` and
  `sorted_merge_parallel4_skip_binary`.
- Final 21-round semi-aware grids: all exact/eligible, relMAD 0.002-0.010;
  blk8bin wins -8.32%/-7.23% t1 and -4.88%/-3.91% t4.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`, geomean
  0.082881 (12.07x), 8 wins, worst 0.159155, complete queries `[q1, q3, q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                                 | Decision                                                                                     |
| --------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------- |
| Branchless binary tail is 10-15% faster than scalar tail in skip microbench | Promote `probe_skip_binary`; block8 matches best kernel medians                              |
| SSE/AVX vector tails are slower than branchless selects                     | Reject vector tail shapes                                                                    |
| blk4bin slower at t1 and near-tie at t4; blk8bin wins all four medians      | Use block8 + binary for both thread shapes; record t4 SF2 sub-margin tie                     |
| Suite geomean 0.085628 -> 0.082881 (11.68x -> 12.07x)                       | Refresh suite under `tpch-suite-fullq3-binary-skip-2026-12-19`; keep prior receipts archived |

## Remaining Unknowns

- AVX2-only hosts still use scalar fallback for the semi helper (feedback 0098).
- After skip-tail acceleration, the merge position chain and match loop are the
  next single-thread limiters; build-mask and skip are now both vectorized/
  branchless.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
