---
id: "0124"
title: "Sorted-merge deferred group accumulation: register locals, unroll clamp and shape admission"
status: done
priority: P1
area: [tpch, join, sorted-merge, accumulation, perf, admission]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Use hardware counters and an analytic RMW model to test whether per-group sums/counts can stay in LLVM SSA registers between matches, capped by a predeclared 1% paired promotion floor"
compat: "Adds defer_group_accum plan flag and admission, grid candidates, and kernel tests; refreshes 28-scenario and Parquet receipts at a new digest; coverage stays 13/22 bounded with general_sota=false."
---

# Sorted-merge deferred group accumulation: register locals, unroll clamp and shape admission

## Summary

After 0123, Q18/Q12 headroom diagnostics pointed at per-row group RMW in the
sorted-merge match loop.

Perf counters showed Q18 at about 17.1 cycles per probe row, 154.6M
instructions and 102.7M cycles for 6,001,215 probe rows across 1,500,000
groups.

The analytic model and paired grid predict a gain only when match density
$R/G$ exceeds the write-back break-even.

A naive register-accumulator candidate regressed Q18 by about 3.5% because
LLVM O3 runtime-unrolled the shorter loop, adding popcount and remainder
branches; adding a self-referential `llvm.loop.unroll.disable` node to

the match loop latches turned the candidate into a win.

### Exploration 1 (accepted): model and paired measurement

- Q18 SF1 paired grid (9 rounds): baseline 35.935 ms vs deferred 34.191 ms (ratio 0.9515, -4.85%), relMAD 0.0103/0.0033, exact.
- Q4 SF1 paired grid: baseline 5.863 ms vs deferred 4.712 ms (ratio 0.8036, -19.64%), relMAD 0.0160/0.0138, exact.
- Q15 SF1 paired grid: baseline 10.532 ms vs deferred 10.327 ms (ratio 0.9806, -1.94%), relMAD 0.0084/0.0067, exact.
- Q12 SF1 paired grid: baseline 33.158 ms vs deferred 32.913 ms (ratio 0.9926, -0.74%), below the predeclared 1% floor; not promoted.
- Negative single-arm shape screen: Q10 6.486 -> 6.824 ms (+5.2%), Q8 6.034 -> 6.345 ms (+5.2%), Q14 12.766 -> 13.048 ms (+2.2%). Admission therefore excludes those mask-heavy sparse shapes.

### Exploration 2 (accepted): admission and source change

- `include/aigen_join.h` adds `defer_group_accum`; `src/aigen_join.c` requires sorted merge and rejects block_pass_buffer.
- `src/aigen_join_codegen.c` keeps per-group sums and count in scalar allocas (promoted to SSA registers by O3), writes them once at `match_done`, and attaches `llvm.loop.unroll.disable` to the deferred match-loop latches.
- `src/aigen_join_bench.c` enables the flag only when `sorted_merge`, no `block_pass_buffer`, `joined_rows > groups`, and not both `build_mask` and `match_mask`. `src/aigen_join_grid.c` exposes a paired baseline/deferred candidate pair for Q4/Q12-style buildmask-scalar and Q15/Q18-style dense paths.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: admission                                                |
| sorted_merge; !block_pass_buffer; joined_rows > groups          |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: deferred group accumulation                              |
| scalar alloca -> SSA register; one write-back at match_done     |
| llvm.loop.unroll.disable on variable-length match loops         |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: paired evidence and suite refresh                        |
| exact oracle; grid receipt; 28 scenarios; Parquet same digest   |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                  | Change                                                                          |
| ------------------------------------------------------- | ------------------------------------------------------------------------------- |
| `include/aigen_join.h`                                  | add `defer_group_accum` plan flag and contract comment                          |
| `src/aigen_join.c`                                      | validate sorted-merge-only and reject block-pass buffering                      |
| `src/aigen_join_codegen.c`                              | scalar group locals, group-end write-back, loop-unroll clamp                    |
| `src/aigen_join_bench.c`                                | shape/data admission and receipt field                                          |
| `src/aigen_join_grid.c`                                 | four paired candidate specs plus defer field in receipt                         |
| `tests/test_join.c`, `tests/test_join_kernel.c`         | validation and exactness tests for defer, matchmask, skipmask, fused, parallel4 |
| `docs/receipts/join-defer-accum-2026-12-21/`            | paired grid receipts for Q18/Q4/Q15/Q12                                         |
| `docs/receipts/tpch-suite-defer-accum-2026-12-21/`      | refreshed 28-scenario suite, manifest and auto-plan                             |
| `docs/receipts/parquet-defer-accum-refresh-2026-12-21/` | refreshed Parquet read/write/grid receipts                                      |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`, `test-parquet-tools` and `test-suite-tools`; local `lint-docs`, `lint-public`, `code-lint`, and `mr-lint`; new kernel exactness cases cover single and four-partition defer, matchmask, skipmask and fused paths.
- Paired grid receipts are exact and eligible; suite manifest validation is zero unresolved with matching source digest; Parquet receipts are quiet-eligible and exact.
- Changed-line coverage: 145 of 157 executable changed lines (92.36%) via gcov over `test_join`, `test_join_kernel` sorted-merge gates, Q18 SF1 plus grid/env paths; the remaining lines are defensive failure returns and unexecuted test-failure branches.

## Decision log

| Observation                                                                                | Decision                                                           |
| ------------------------------------------------------------------------------------------ | ------------------------------------------------------------------ |
| Perf model and Q18 counters show RMW headroom, but naive register candidate regresses 3.5% | Inspect JIT disassembly and clamp loop unrolling before promotion  |
| Q18/Q4/Q15 paired grids win 4.9%/19.6%/1.9%, Q12 wins only 0.74%                           | Promote only shape/density-admitted cases; keep Q12 below 1% floor |
| Q10/Q8/Q14 diagnostic arms regress 5.2%/5.2%/2.2%                                          | Add admission exclusion for sparse build-mask+match-mask shapes    |
| 28-scenario suite geomean improves and remains 13/22                                       | Keep `general_sota=false`; refresh all same-digest receipts        |

## Results

Paired grid SF1 kernels (quiet core 60, 9 rounds, exact):

| Case    | Baseline  | Deferred  | Ratio  | Change  | relMAD        |
| ------- | --------: | --------: | -----: | ------: | ------------: |
| Q18 SF1 | 35.935 ms | 34.191 ms | 0.9515 | -4.85%  | 0.0103/0.0033 |
| Q4 SF1  | 5.863 ms  | 4.712 ms  | 0.8036 | -19.64% | 0.0160/0.0138 |
| Q15 SF1 | 10.532 ms | 10.327 ms | 0.9806 | -1.94%  | 0.0084/0.0067 |
| Q12 SF1 | 33.158 ms | 32.913 ms | 0.9926 | -0.74%  | 0.0023/0.0044 |

The refreshed 28-scenario suite
(`docs/receipts/tpch-suite-defer-accum-2026-12-21/`) has zero unresolved
items, matching source digest, thirteen complete queries

`[q1, q10, q11, q12, q14, q15, q18, q19, q3, q4, q6, q7, q8]`,
geometric-mean ratio 0.129216 (7.74x), 28 wins and worst case 0.398902.

Refreshed Parquet receipts at the same digest: read 28.432/56.521 ms (ratios
0.233102/0.255426); write compare 123.343/255.010 ms (ratios
0.276262/0.284046). `general_sota` stays false.

## Remaining Unknowns

- Loop-unroll metadata is needed for the current LLVM 14 O3 pipeline; future compiler changes require rechecking disassembly and paired receipts.
- The mask-heavy build_mask+match_mask path remains excluded; a separate model of mask construction and branch misses is future work.
- Q12 is below the 1% floor; deferred accumulation is not promoted there even though the paired grid point estimate is slightly lower.
- Deferred accumulation is single-thread/partition-local; four-thread merge remains future coverage work.
