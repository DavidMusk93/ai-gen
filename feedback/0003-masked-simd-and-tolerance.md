---
id: "0003"
title: "masked_simd measured, and the exactness gate corrected to allow reassociation"
status: done
priority: P1
area: [codegen, measurement, plan]
created: 2026-12-16
updated: 2026-12-16
target_gain: "Close the loop's named gap with a measurement, and fix a gate that would have rejected a correct candidate"
compat: "Adds AIGEN_STRATEGY_MASKED_SIMD and aigen_result_close; auto-bench's exactness gate now uses counts-exact plus a relative sum tolerance, with the digest reported instead of gated."
---

## Summary

The gap auto-plan named in round 2 was implemented -- four rows per
iteration as a vector of group indices, then one masked accumulation per
declared group -- and measured against the three existing strategies.

It loses, by a lot, and the cost model explains why: work per four rows is
`capacity x aggregates` vector operations instead of `aggregates` scalar
ones.

| Plan (groups)  | scalar O3 | masked_simd O3 | penalty      |
| -------------- | --------: | -------------: | -----------: |
| `q1_noavg` (6) | 6.26 ms   | 14.04 ms       | 2.24x slower |
| `q1` (6)       | 7.05 ms   | 16.51 ms       | 2.34x slower |
| `q1x` (24)     | 8.20 ms   | 64.64 ms       | 7.88x slower |

The penalty grows with capacity exactly as the model predicts, which is the useful
part: the next candidate (`prefilter_twopass`) is now specified by a model that has
been checked against two capacities, not by hope.

## The gate this round had to fix

`masked_simd` produced a different result digest from the scalar kernel
while computing the same answer: the horizontal reduction sums four lanes
first, then adds, so the floating-point additions are reassociated.

auto-bench's gate was `digest == oracle digest`, which would have rejected a
**correct** candidate for being written differently.

| Gate                    | Wrong for                                            | Now                                                                                                   |
| ----------------------- | ---------------------------------------------------- | ----------------------------------------------------------------------------------------------------- |
| bit-identical digest    | any vectorized or reordered floating-point reduction | counts and the group set exact, sums within 1e-9 relative; digest still reported as an identity field |
| counts within tolerance | a wrong row hiding behind an epsilon                 | counts stay exact at every tolerance                                                                  |

`aigen_result_close` is the single implementation; the harness and auto-bench both
call it, so "correct" means the same thing in both places.

## Architecture / Flow

```text
four rows -> group index per lane -> <4 x i64> group vector
                                    |
        for each declared group g:  icmp eq + keep -> <4 x i1> mask
                                    |
        per aggregate: <4 x f64> expr, select(mask, expr, 0), horizontal add
                                    |
                     sums[g][a] += reduced    counts[g] += popcount(mask)
```

```text
work per 4 rows:  capacity x aggregates  (vector)
work per 4 rows:            aggregates   (scalar, scattered)
decision: 6 groups x 6 aggregates = 36 vector ops loses to 6 scalar ones
          but the ratio degrades gracefully only if the vector ops are 1/4 cost;
          on this AVX-only host they are not, and at 24 groups the penalty is 7.9x
```

## Code targets

| Path                              | Role                                                                                |
| --------------------------------- | ----------------------------------------------------------------------------------- |
| `src/aigen_codegen.c`             | `emit_rows_masked`, vector helpers, merged single-body loop for the masked strategy |
| `src/aigen_plan.c`                | `aigen_result_close`                                                                |
| `include/aigen.h`                 | strategy enum value, close declaration                                              |
| `src/aigen_autobench.c`           | exactness via `aigen_result_close`, strategy list extended                          |
| `tests/test_plan.c`               | close/tolerance gates, including "a count difference is not close at any tolerance" |
| `docs/receipts/autobench-r3.json` | the 24-candidate round that rejected masked_simd                                    |

## Verification gates

| Gate                           | Proves                                                                                      |
| ------------------------------ | ------------------------------------------------------------------------------------------- |
| `make test` / `make test-filc` | the new comparison and plan validation pass in both toolchains                              |
| auto-bench r3                  | masked_simd is exact (within tolerance) and 2.2-7.9x slower, at both capacities             |
| auto-bench r4                  | the surviving pair re-measured at 15 rounds: O2 vs O3 lead 0.34%, tie broken by compile CPU |
| SF1 round                      | the same ordering holds at 6,001,215 rows (see the scale note below)                        |

## Scale check (SF1, 6,001,215 rows, 7 rounds)

| Candidate                 | median    | ns/row |
| ------------------------- | --------: | -----: |
| `q1_noavg/scalar/O2`      | 62.38 ms  | 10.39  |
| `q1_noavg/scalar/O3`      | 63.76 ms  | 10.63  |
| `q1/scalar/O3`            | 75.12 ms  | 12.52  |
| `q1x/scalar/O3`           | 85.75 ms  | 14.29  |
| `q1_noavg/branchless/O3`  | 76.15 ms  | 12.69  |
| `q1_noavg/masked_simd/O3` | 148.17 ms | 24.69  |

The ordering is unchanged at ten times the rows, and the kernel's per-row
cost is flat (10.3 ns at SF0.1, 10.4 ns at SF1): it is compute-bound, not
bandwidth-bound.

DuckDB's advantage compresses with scale -- 4.2-5.8x at SF0.1 against 2.86x
at SF1 (63.06 ms vs 180.47 ms) because its per-row cost falls as the table
size amortises its fixed work, while the kernel's stays flat.

## Decision log

| Date       | Decision                                                                                                                                                                                                                            |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-12-16 | Implement the strategy the plan named, even though the model predicted a loss: a rejected candidate with numbers is worth more than an unmeasured opinion, and the model is now validated at two capacities.                        |
| 2026-12-16 | Replace digest equality with counts-exact plus relative sum tolerance. The old gate would have rejected a correct vectorized kernel; the digest stays in the receipt as an identity field.                                          |
| 2026-12-16 | Keep the masked path in the codebase as a measured-rejected candidate rather than deleting it: it is the reference implementation of "no scatter", and the next time a plan has one group and many aggregates the trade may invert. |
| 2026-12-16 | Next gap (`prefilter_twopass`) targets the 20-25% that the branchless strategies spend on discarded rows, without the capacity multiplier.                                                                                          |
