---
id: "0096"
title: "Semi rebuild exploration: SSE2 direct bit packing wins, byte table and ctz mask rejected"
status: done
priority: P1
area: [join, multi-table, semi-join, perf, codegen, suite]
created: 2026-12-19
updated: 2026-12-19
target_gain: "Explore three orthogonal semi-join levers in one round: membership representation, semi-mask codegen shape, and rebuild packing; promote only measured wins while keeping portable fallbacks"
compat: "Two-table and kernel codegen protocols are unchanged. The sequential i8 equality rebuild gains a direct bitset-word path with an SSE2 movemask fast path and a portable SWAR fallback (Fil-C/non-SSE2); all other predicates retain byte staging + SWAR packing. Byte-membership and ctz-mask prototypes were diagnostic only and reverted."
---

# Semi rebuild exploration: SSE2 direct bit packing wins, byte table and ctz mask rejected

## Summary

This round explored three independent levers on the full-Q3 semi path in one
batch, keeping each decision receipt-driven and the design extensible:

1. **Membership representation** (diagnostic microbench, actual orders/customer
   data, 51 reps median): dense bitset lookup on 1.5M build rows is 1.899 ms
   SF1 / 3.916 ms SF2, while a dense byte table is 2.201 / 4.575 ms
   (+15.9% / +16.8% slower). The bitset stays in L1 (18-37 KB) while the byte
   table spills to L2 (150-300 KB), and the extra ~0.01 ms saved by skipping
   SWAR packing cannot offset the kernel lookup loss. **Rejected.**
2. **Semi-mask codegen shape** (paired A/B, 7 rounds, straight-line vs ctz
   compact loop): ctz is 22.8%/21.2% slower at t1 (10.155 -> 12.473 ms SF1,
   21.316 -> 25.830 ms SF2) and 113.7%/12.7% slower in the noisy t4 arm
   (1/7 and 2/7 wins). The loop-carried result phi dominates despite fewer
   tested lanes. **Rejected.** Receipt: `paired-ctz-negative.json`.
3. **Rebuild packing** (promoted): for sequential inner keys with a single i8
   equality predicate, build the bitset word directly from the value column.
   The SSE2 path loads 16 bytes, compares to a splatted bound and folds
   `_mm_movemask_epi8` into the word; the portable SWAR fallback does the same
   with zero-byte detection and the multiply gather for 8-byte groups. The
   intermediate byte scratch buffer, its memset and the separate pack pass are
   skipped. Other predicates keep the byte-staging path.

The fill pipeline stays extensible: input resolution, scan/representation and
packing are separate stages; the direct path is selected by a small set of
shape conditions and falls back to the SWAR portable path under Fil-C/non-SSE2.

Paired A/B against merged main `c9443db` (11 rounds, predeclared 1% total
margin, pinned core 16 for t1 and cores 16-19 for t4):

| Scenario       | Base median | Candidate median | Change | Wins  | semi phase (base -> cand) |
| -------------- | ----------: | ---------------: | -----: | ----: | ------------------------: |
| Q3 full SF1 t1 | 10.257 ms   | 10.158 ms        | -0.96% | 10/11 | 93.4 us -> 17.7 us        |
| Q3 full SF2 t1 | 21.410 ms   | 21.275 ms        | -0.63% | 11/11 | 190.8 us -> 20.9 us       |
| Q3 full SF1 t4 | 2.888 ms    | 2.786 ms         | -3.54% | 11/11 | included in total         |
| Q3 full SF2 t4 | 5.800 ms    | 5.664 ms         | -2.36% | 9/11  | included in total         |

The semi phase itself drops 5-9x and the t4 totals clear the 1% margin at
both scales.

At t1 the semi phase is under 1% of total time, so total-time change is
below the 1% total margin despite consistent wins; the change is promoted
because t4 clears margin, the targeted phase shrinks 5-9x, and t1

improves without regression. Receipt: `paired-sse2.json`.

Refreshed complete-Q3 suite
`docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/manifest.json`:

| Scenario       | ai-gen median | DuckDB 2.0.1 | ratio    | speedup |
| -------------- | ------------: | -----------: | -------: | ------: |
| Q3 full SF1 t1 | 10.349 ms     | 50.616 ms    | 0.204468 | 4.89x   |
| Q3 full SF2 t1 | 21.436 ms     | 98.292 ms    | 0.218081 | 4.59x   |
| Q3 full SF1 t4 | 2.787 ms      | 21.457 ms    | 0.129889 | 7.70x   |
| Q3 full SF2 t4 | 5.664 ms      | 38.734 ms    | 0.146229 | 6.84x   |
| Q1 SF1         | 5.828 ms      | 246.659 ms   | 0.023628 | 42.3x   |
| Q1 SF2         | 11.614 ms     | 493.699 ms   | 0.023524 | 42.5x   |
| Q6 SF1         | 2.972 ms      | 23.896 ms    | 0.124367 | 8.04x   |
| Q6 SF2         | 5.702 ms      | 46.963 ms    | 0.121406 | 8.24x   |

`scripts/auto_plan.py --suite` reports 8 scenarios, zero unresolved,
`matches_tree: true` at source digest
`50e0b2528dba709d789858608cd232ea86509a3e58dbf49af59c525ee979194c`, eight

wins, geometric mean 0.095822 (10.44x), worst 0.218081, complete queries
`[q1, q3, q6]`, still **bounded-specialized-suite** with
`general_sota=false`.

The 0095 suite remains archived at
`docs/receipts/tpch-suite-fullq3-mask-matrix-2026-12-19/`.

## Architecture / Flow

```text
graph: flat
[explore three semi axes in one round]
  |-- representation: bitset 1.899/3.916ms vs byte table 2.201/4.575ms -> bitset wins, reject byte
  |-- mask codegen: straight-line 10.155/21.316ms vs ctz 12.473/25.830ms -> straight-line wins, reject ctz
  '-- rebuild packing: SSE2 direct bitset words (SWAR fallback) -> semi 93/191us -> 18/21us
                         |
[promote direct packing; t4 total -3.54%/-2.36%, suite geomean 10.30x -> 10.44x]
```

## Code and receipt targets

| Target                                                  | Change                                                                           |
| ------------------------------------------------------- | -------------------------------------------------------------------------------- |
| `src/aigen_join.c`                                      | Direct sequential i8 equality bitset packing with SSE2 fast path + SWAR fallback |
| `docs/receipts/join-fullq3-semi-fill-sse2-2026-12-19/`  | Paired SSE2 result and rejected ctz paired A/B results                           |
| `docs/receipts/tpch-suite-fullq3-semi-sse2-2026-12-19/` | Refreshed complete-Q3 suite receipts, manifest and auto-plan                     |
| `feedback/0096-semi-fill-sse2-direct-pack.md`           | This note                                                                        |

## Verification gates

- `test_join`: 2 exact cases including sequential i8 equality direct path.
- Sorted gate: 26 exact cases; Fil-C build exercises the portable SWAR fallback.
- Paired A/B: SSE2 candidate wins all t4 rounds 11/11 and 9/11, t1 10/11 and
  11/11; rejected ctz candidate recorded for reference.
- Complete-Q3 suite: 8 scenarios, 0 unresolved, `matches_tree: true`,
  geomean 0.095822 (10.44x), 8 wins, complete queries `[q1, q3, q6]`.
- Repository gates before merge: `make verify test`, `test-filc`,
  `check-policy`, `test-flow-tools`, `test-suite-tools`, `test-asan`,
  `test-lane`, `release-flow`, `lint-docs`, `check-public-tree.py`, CI gates.

## Decision log

| Observation                                                                     | Decision                                                                                                     |
| ------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------ |
| Byte membership lookup is 16-17% slower than L1 bitset                          | Reject byte-table representation; keep dense bitset as the kernel-facing form                                |
| Ctz compact semi mask is 13-23% slower in generated code                        | Reject; straight-line 32-lane semi mask remains                                                              |
| SSE2 direct bitset packing halves-to-fifths the semi phase (93/191 -> 18/21 us) | Promote with portable SWAR fallback; t4 total clears 1% margin, t1 improves below margin with all-round wins |
| Suite geomean 0.097041 -> 0.095822 (10.30x -> 10.44x)                           | Refresh suite under a new directory; keep prior receipts archived                                            |

## Remaining Unknowns

- The merge position chain remains the single-thread limiter from 0087.
- Only 3 of 22 TPC-H queries are represented; `general_sota` stays false.
- Parallel semi rebuild inside existing grid worker threads is now marginal
  because the phase is 18-43 us; focus should return to probe/merge or wider
  query coverage.
- Other predicate shapes still use byte staging + SWAR packing; direct paths
  for i32/f64 predicates are possible extensions.
