---
id: "0117"
title: "TPC-H coverage 7/22 -> 8/22: Q19 three-branch OR join, exact container class and predicate-count block width"
status: done
priority: P1
area: [tpch, join, coverage, q19, strategy, export, exactness, methodology]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Assess remaining optimization space after 0116, then extend complete TPC-H coverage with Q19 by decomposing three OR branches into mutually exclusive sparse brand passes and let probe predicate count select skip-block width"
compat: "Adds Q19 export encodings, three-branch join plans and atom formatter, compare_q19 paired-sumption tool, auto_plan/suite acceptance and tests; updates sparse scalar skip width to block32 for probes with three or more predicates while one/two-predicate probes keep block16. Existing Q1/Q3/Q4/Q6/Q10/Q14/Q15 scenarios remain exact. Complete coverage becomes 8/22 with general_sota=false; receipts refreshed at the new source digest."
---

# TPC-H coverage 7/22 -> 8/22: Q19 three-branch OR join, exact container class and predicate-count block width

## Summary

Motivation: after 0116 completed Q10, single-thread Q4/Q10/Q14/Q15 strategy
is already admission-driven and local micro-headroom is narrow.

This round extends complete TPC-H query coverage with Q19: its three OR
branches are decomposed into three conjunctive branch plans over disjoint
brands (`Brand#12`, `#23`, `#34`), exact scale-10000 revenue atoms and

timed kernels are summed, and the result is checked against DuckDB's
standard Q19 SQL. The new four-predicate scalar probe shape also exposed and
resolved a shared sparse-width rule.

### Exploration 1 (accepted): Q19 branch encodings and exact container membership

- `scripts/export_tpch.py` adds Q19 part/lineitem encodings: brand digits
  (`Brand#12` -> 12), an exact container membership class (1=SM
  CASE/BOX/PACK/PKG, 2=MED BAG/BOX/PKG/PACK, 3=LG CASE/BOX/PACK/PKG, else 0),
  part size, quantity in cents, and first characters of shipmode/shipinstruct
  (`A` selects AIR/AIR REG, `D` selects DELIVER IN PERSON in the TPC-H domain).
  Parquet mirrors keep raw part/lineitem columns for the standard DuckDB SQL.
- The first prefix encoding (`S`/`M`/`L`) was rejected: the TPC-H container
  domain has 40 values, so `S` also matched SM BAG/CAN/DRUM/JAR and summed
  61.18b atoms vs DuckDB's 30.84b on SF1. Exact container-class membership
  fixed the mismatch and matched all branch atoms.
- `src/aigen_join_bench.c` adds `q19` plans selected by `--q19-branch 1|2|3`:
  four build predicates (brand code, container class, size range) and four
  scalar probe predicates (quantity bounds, shipmode, shipinstruct), SUM
  `l_extendedprice * (100 - l_discount)`, and an atom formatter.
- `scripts/compare_q19.py` runs the three branch kernels per timed visit,
  checks each branch against its plan oracle, sums their exact atoms and
  compares the total against DuckDB's one-query standard Q19 DECIMAL result.
  `scripts/auto_plan.py` uses an answer-tool registry and accepts
  `compare_q19` receipts; tests and Makefile gates cover the parser and SQL.

### Exploration 2 (accepted): predicate count selects sparse skip width

- Q19 has four scalar probe predicates. A quick branch sweep showed block32
  beats block16 native/prefetch, while dense fused is ~2.1x slower and forced
  hash is exact but 6-14x slower; block8 is flat/worse.
- Paired A/B on core 60 (11 rounds, summed branch kernels, identical atoms):
  SF1 7.743 -> 7.212 ms (ratio 0.9315, block32 wins 11/11); SF2 16.024 ->
  14.634 ms (ratio 0.9132, block32 wins 11/11).
- Policy: sparse scalar probes with one or two predicates keep block16 native;
  sparse scalar probes with three or more predicates use block32 native; RHS
  column probes keep block32 generic. Q4 (RHS), Q10 (one scalar), Q14 promo
  (two scalars) and Q15 dense are unchanged.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0116 optimization headroom check                    |
| shared strategy tuned; structural work low-return               |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: TPC-H Q19 OR-branch decomposition                        |
| disjoint brand passes; exact class; scalar predicates           |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: predicate-count sparse width and exact suite             |
| block16 for <=2 scalar; block32 for >=3/RHS; 8/22 bounded       |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                            | Change                                                                            |
| ------------------------------------------------- | --------------------------------------------------------------------------------- |
| `scripts/export_tpch.py`                          | Q19 part/lineitem encodings, exact container membership class and Parquet mirrors |
| `src/aigen_join_bench.c`                          | Q19 branch plans, atom formatter, predicate-count skip-width policy               |
| `scripts/compare_q19.py`                          | Paired three-pass atom comparison against standard Q19 SQL                        |
| `scripts/auto_plan.py`, `tests/test_auto_plan.py` | Answer-tool registry accepts and validates `compare_q19` scenarios                |
| `tests/test_compare_q19.py`                       | Branch parser and standard-query guards                                           |
| `docs/receipts/tpch-suite-q19-2026-12-21/`        | Refreshed 18-scenario suite receipts including Q19 SF1/SF2                        |
| `docs/receipts/parquet-q19-refresh-2026-12-21/`   | Refreshed Parquet read/write/grid receipts at the same digest                     |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Refreshed paired receipts and 18-scenario suite at the new source digest.

## Decision log

| Observation                                                                      | Decision                                                               |
| -------------------------------------------------------------------------------- | ---------------------------------------------------------------------- |
| Q19 adds a three-branch OR shape over sparse brand/container/size builds         | Decompose into three disjoint-brand branch plans summed by exact atoms |
| Container prefix S overmatched 8 of 40 container values (61.18b vs 30.84b atoms) | Encode exact Q19 container membership class; re-export and verify      |
| Q19 block32 wins paired 11/11 at both scales (-6.9% SF1, -8.7% SF2)              | Select block32 for sparse scalar probes with >=3 predicates            |
| Dense fused ~2.1x slower and forced hash exact but 6-14x slower                  | Keep admitted sparse sorted-merge path; record negative diagnostics    |
| Suite gains eighth complete query with zero unresolved items                     | Claim remains bounded-specialized-suite, `general_sota=false` (8/22)   |

## Results

Paired quiet-eligible receipts at digest
`deb83be956bbb9fa9594d03e206aa4b7fd549d113f6a65d80faf8de9db55ee43`:

| Scenario | ai-gen Q19 | DuckDB     | ratio    | branch atoms (1 / 2 / 3)                        | total atoms    | groups | object bytes |
| -------- | ---------: | ---------: | -------: | ----------------------------------------------: | -------------: | -----: | -----------: |
| SF1      | 7.402 ms   | 115.990 ms | 0.063817 | 2,767,687,722 / 8,141,813,619 / 19,928,929,237  | 30,838,430,578 | 485    | 17160        |
| SF2      | 14.707 ms  | 223.878 ms | 0.065693 | 3,484,961,320 / 13,935,758,251 / 39,545,058,429 | 56,965,778,000 | 966    | 17160        |

Q19 per-branch medians are 2.427/2.478/2.486 ms SF1 and 4.860/4.881/4.970 ms
SF2; every branch kernel matches its plan oracle and the summed atom matches
DuckDB's standard Q19 SQL on both scales.

The refreshed 18-scenario suite (`docs/receipts/tpch-suite-q19-2026-12-21/`)
has zero unresolved items, matching tree digest, eight complete queries
`[q1, q10, q14, q15, q19, q3, q4, q6]`, geomean ratio 0.104975

(9.53x), 18 wins and worst case 0.244843 (Q15 SF1).

Refreshed Parquet receipts at the same digest: read 28.273/56.548 ms (ratios
0.232147/0.254344), eager 126.921/253.889 ms, write compare 120.842/253.469
ms (ratios 0.276766/0.282982), write grid turbo 122.58/249.04 ms

vs scalar 136.59/286.24 ms at identical bytes inside the 5% budget (byte
ratios 1.027783/1.027797). TPC-H coverage moves from 7/22 to 8/22;
`general_sota` stays false.

## Remaining Unknowns

- Q19's container membership class is a workload encoding; Parquet keeps the
  raw container strings and DuckDB's standard `IN` lists verify exactness on
  every receipt.
- Q19 three-pass sum relies on disjoint brands; a future OR shape with
  overlapping branches needs row-level union semantics instead of summing.
- Q19 is single-thread only; four-thread Q4/Q10/Q14/Q15/Q19 remain future
  coverage work; complete TPC-H coverage stays bounded at 8 of 22 with
  `general_sota=false`.
