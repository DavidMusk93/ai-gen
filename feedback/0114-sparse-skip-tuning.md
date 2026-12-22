---
id: "0114"
title: "Sparse skip tuning: RHS-aware block width and native target for scalar predicates"
status: done
priority: P1
area: [tpch, join, q4, q14, strategy, codegen, tuning, methodology]
created: 2026-12-20
updated: 2026-12-20
target_gain: "Tune the sparse sorted-merge skip path by probe predicate shape: scalar-only probes use 16-row blocks compiled native, RHS column probes use 32-row blocks generic; dense builds stay fused"
compat: "Refines 0113 sparse strategy selection using already validated layout RHS information and existing plan flags; no kernel semantic change. Receipts refreshed at the new digest, 5/22 coverage and general_sota=false unchanged."
---

# Sparse skip tuning: RHS-aware block width and native target for scalar predicates

## Summary

Motivation: 0113 admitted skip-block=8 for every sparse build but swept only
one width/target combination.

Data and predicate shape matter: Q4 has a column-to-column RHS predicate
while Q14 promo has two scalar shipdate bounds. A sweep of block widths
4/8/16/32/64, prefetch on/off and native target shows different winners.

### Exploration 1 (accepted): scalar-only probes prefer 16-row native blocks

- Q14 promo scalar predicates: block16 + native_target=1 reaches 4.84/9.96 ms
  SF1/SF2 in paired repeats versus block8 generic 5.88/11.80 ms (~11% faster);
  block32 is similar 5.45/11.24 generic, block64 regresses 6.24 ms.
- Policy: sparse build and no RHS probe predicates -> block16, binary tail,
  prefetch, native target=1.

### Exploration 2 (accepted): RHS column probes prefer 32-row generic blocks

- Q4 RHS predicates: block32 generic 6.01/12.63 ms beats block8 6.33/13.01 ms;
  enabling native target is neutral/slightly worse (6.14/12.78 ms), block64 no
  better. Prefetch remains beneficial.
- Policy: sparse build with any RHS probe predicate -> block32, binary tail,
  prefetch, native target=0. Dense builds keep the fused path untouched.
- Diagnostic overrides (`AIGEN_SKIP_BLOCK_N`, `AIGEN_NO_PREFETCH`,
  `AIGEN_SKIP_NATIVE`) remain for sweep reproduction.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: validated sparse join layout                             |
| build passing fraction <= 50%; probe predicate shapes           |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: predicate-shape strategy                                 |
| scalar-only: block16 native                                     |
| RHS present: block32 generic                                    |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact receipts and suite                                 |
| Q4/Q14 improved; dense Q14 unchanged; 5/22 bounded claim        |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                             | Change                                                                |
| -------------------------------------------------- | --------------------------------------------------------------------- |
| `src/aigen_join_bench.c`                           | Sparse strategy chooses block/native from probe RHS shape; sweep envs |
| `docs/receipts/parquet-sparse-refresh-2026-12-20/` | Refreshed read/write receipts and write grid                          |
| `docs/receipts/tpch-suite-sparse-2026-12-20/`      | 12-scenario suite with tuned sparse strategy                          |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Refreshed paired receipts and 12-scenario suite at the new source digest.

## Decision log

| Observation                                                             | Decision                                                                |
| ----------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| Q14 scalar probe block16 natively compiled beats block8 generic by ~11% | Select block16 + native target for sparse scalar-only probes            |
| Q4 RHS probe block32 generic beats block8 by ~3-5%; native neutral      | Select block32 + generic target when any probe predicate has RHS column |
| Block64 regresses and dense builds still prefer fused masks             | Keep threshold/dense strategy from 0113; no global flag change          |
| Exact answers unchanged across sweep                                    | Keep auto admission and record env diagnostics                          |

## Results

Paired quiet-eligible receipts at digest
`284c2c3d87319abc0275cb12c0e24c4413ceba709bac929f622a2a701982698a`:

| Scenario           | tuned sparse | prior 0113 | DuckDB    | new ratio | prior ratio |
| ------------------ | -----------: | ---------: | --------: | --------: | ----------: |
| Q4 SF1             | 6.074 ms     | 6.280 ms   | 36.523 ms | 0.166297  | 0.168846    |
| Q4 SF2             | 12.674 ms    | 12.906 ms  | 71.651 ms | 0.176892  | 0.180246    |
| Q14 promo join SF1 | 5.061 ms     | 5.881 ms   | -         | -         | -           |
| Q14 promo join SF2 | 10.117 ms    | 11.804 ms  | -         | -         | -           |
| Q14 hybrid SF1     | 7.537 ms     | 8.361 ms   | 34.927 ms | 0.215785  | 0.233842    |
| Q14 hybrid SF2     | 15.711 ms    | 17.245 ms  | 69.756 ms | 0.225225  | 0.233333    |

Q4 improves 3.3%/1.8% and Q14 hybrid 9.9%/8.9%; dense Q14 single-pass stays
fused.

The refreshed 12-scenario suite
(`docs/receipts/tpch-suite-sparse-2026-12-20/`) has zero unresolved items,
five complete queries, geomean ratio 0.116949 (8.55x), 12 wins and worst

case 0.225225.

Refreshed Parquet receipts at the same digest: read 28.163/56.462 ms (ratios
0.233524/0.254693), write compare 121.568/254.525 ms (ratios
0.276326/0.282549), write grid turbo 120.15/259.00 ms vs scalar

136.20/284.04 ms at identical bytes inside the 5% budget. TPC-H coverage
remains 5/22; `general_sota` stays false.

## Remaining Unknowns

- Block-size optimum is sampled at powers of two; finer selectivity/width
  curves remain future tuning.
- Probe scans still read predicate columns for every row; range-block pruning
  or column pruning needs layout changes.
- TPC-H completeness remains 5 of 22; unmodified SQL parsing and full-suite
  coverage remain out of scope, so `general_sota` stays false.
