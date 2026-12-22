---
id: "0116"
title: "TPC-H coverage 6/22 -> 7/22: Q10 quarter/RETURNFLAG join with carried-key top-20"
status: done
priority: P1
area: [tpch, join, coverage, q10, export, exactness, methodology]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Assess remaining optimization space after 0115, then extend complete TPC-H coverage with Q10 quarter-orderdate and R-returnflag join folded by carried o_custkey to top-20 customer revenue"
compat: "Adds Q10 customer/nation/lineitem export flags, join benchmark plan and top-20 formatter, compare_q10 receipt tool, auto_plan/suite acceptance and tests; existing Q1/Q3/Q4/Q6/Q14/Q15 scenarios remain exact. Complete coverage becomes 7/22 with general_sota=false; receipts refreshed at the new source digest."
---

# TPC-H coverage 6/22 -> 7/22: Q10 quarter/RETURNFLAG join with carried-key top-20

## Summary

Motivation: after 0115 completed Q15, the remaining Q15/Q4/Q14 single-thread
micro-headroom is narrow: dense/sparse strategy, block width/native target
and exact winner folding are admission-driven, and further gains

would require shared-policy structural rewrites.

This round extends complete TPC-H query coverage with Q10: orders in one
quarter joined to `R`-returnflag lineitems, per-order exact revenue atoms
folded by carried `o_custkey`, and the top-20 customer revenue winners

checked against DuckDB's standard four-table SQL.

### Exploration 1 (accepted): complete Q10 join with carried-key top-20

- `scripts/export_tpch.py` adds Q10 exports: full orders are reused from the
  existing orderkey/custkey/orderdate/shippriority export; lineitem is clustered
  by orderkey with returnflag encoded as its ASCII i32 code (so the probe
  predicate is a scalar i32 and can use the vector match mask), with price
  cents and discount percent preserving exact scale-10000 revenue atoms.
  Parquet mirrors keep raw returnflag/price/discount and full customer plus
  separate nation attributes for DuckDB.
- `src/aigen_join_bench.c` adds a `q10` plan: quarter `o_orderdate` build bounds
  8674..8766, probe scalar `l_returnflag == 'R'`, SUM
  `l_extendedprice * (100 - l_discount)`, carried `o_custkey`, and a formatter
  that folds order groups by carried customer into deterministic top-20
  `custkey:atoms` rows.
- `scripts/compare_q10.py` pairs the kernel against DuckDB's standard Q10 SQL
  with exact DECIMAL arithmetic and validates the top-20 `(custkey, atom)` rows
  plus customer/nation attribute projection from the same keys.
  `scripts/auto_plan.py` and tests accept and validate `compare_q10` receipts.

### Exploration 2 (accepted/negative): Q10 strategy sweep

Quick unpaired five-repeat bench sweeps on core 16 (same direction as the
paired runner) confirm the admitted sparse scalar policy:

- SF1/SF2 default sparse block16 + native + prefetch: 6.75/15.16 ms quick.
- Block32 is within noise (6.79/15.03 ms; SF1 +0.7%, SF2 -0.8%) and is not
  promoted; block8 regresses +9.8%/+9.0%.
- Disabling prefetch regresses +12.2%/+8.0%; disabling native target regresses
  +11.4%/+11.0%; forcing dense fused regresses +41.1%/+29.0%; forced hash is
  exact but 5.5x/5.2x slower (37.0/78.8 ms).
- Admin: Q10's returnflag is encoded as i32 rather than i8 so the generic
  match-mask admission stays on the measured sparse-fast path; no engine
  semantic change is needed.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0115 headroom check                                 |
| Q15/Q4/Q14 single-thread admission tuned; structural work high  |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: TPC-H Q10 coverage extension                             |
| quarter orders + R lineitem -> carried custkey top-20           |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact receipts and bounded suite                         |
| DECIMAL atoms; folded top-20; coverage 6/22 -> 7/22             |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                            | Change                                                          |
| ------------------------------------------------- | --------------------------------------------------------------- |
| `scripts/export_tpch.py`                          | Q10 customer/nation/lineitem binary and Parquet exports         |
| `src/aigen_join_bench.c`                          | Q10 plan, carried-key top-20 formatter and query validation     |
| `scripts/compare_q10.py`                          | Paired standard-Q10 DuckDB comparison with exact top-20 checks  |
| `scripts/auto_plan.py`, `tests/test_auto_plan.py` | Accept and validate `compare_q10` suite scenarios               |
| `tests/test_compare_q10.py`                       | Answer parser, DECIMAL atom/tie order and standard-query guards |
| `docs/receipts/tpch-suite-q10-2026-12-21/`        | Refreshed suite receipts including Q10 SF1/SF2                  |
| `docs/receipts/parquet-q10-refresh-2026-12-21/`   | Refreshed Parquet read/write/grid receipts at the same digest   |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Refreshed paired receipts and 16-scenario suite at the new source digest.

## Decision log

| Observation                                                                                | Decision                                                             |
| ------------------------------------------------------------------------------------------ | -------------------------------------------------------------------- |
| Q10 adds a distinct four-table shape with sparse quarter build + R probe predicate         | Extend complete coverage with Q10 SF1/SF2 single-thread scenarios    |
| Sparse block16/native/prefetch is fastest; block32 tie, block8/prefetch/native off regress | Keep shared sparse policy; no Q10-specific flag change               |
| Forced dense fused is 29-41% slower; forced hash is exact but >5x slower                   | Keep admitted sorted-merge sparse path; record hash as negative      |
| Q10 receipt is exact top-20 and 19.5x/26.5x faster than DuckDB                             | Promote Q10 as seventh complete query; geomean improves to 8.89x     |
| Suite gains seventh complete query with zero unresolved items                              | Claim remains bounded-specialized-suite, `general_sota=false` (7/22) |

## Results

Paired quiet-eligible receipts at digest
`39ec6c82d03045bf39346f949497314aa332580ac4b6e34ba8eb6d37e5e97e37`:

| Scenario | ai-gen Q10 | DuckDB     | ratio    | winner key | winner atoms  | groups | joined rows | object bytes |
| -------- | ---------: | ---------: | -------: | ---------: | ------------: | -----: | ----------: | -----------: |
| SF1      | 6.789 ms   | 132.152 ms | 0.051373 | 57040      | 7,342,352,455 | 57069  | 114,705     | 4192         |
| SF2      | 12.063 ms  | 320.056 ms | 0.037689 | 104737     | 8,169,932,685 | 114544 | 229,871     | 4192         |

Q10 top-20 customer keys and exact scale-10000 revenue atoms match DuckDB's
standard four-table DECIMAL SQL on both scales (`compare-q10-sf1/2.json`);
customer/nation attributes are checked from the same winning keys

(SF1 `Customer#000057040` / `JAPAN`, SF2 `Customer#000104737` / `RUSSIA`),
and kernel groups match the reference oracle with zero mismatches.

The refreshed 16-scenario suite (`docs/receipts/tpch-suite-q10-2026-12-21/`)
has zero unresolved items, matching tree digest, seven complete queries
`[q1, q3, q4, q6, q10, q14, q15]`, geomean ratio 0.112442 (8.89x), 16

wins and worst case 0.243348 (Q15 SF2); the geomean improvement versus 0115
reflects adding fast Q10 scenarios rather than old-scenario regression.

Refreshed Parquet receipts at the same digest: read 28.231/56.583 ms (ratios
0.234203/0.254140), eager 127.398/254.169 ms, write compare 120.865/252.907
ms (ratios 0.273856/0.281308), write grid turbo 121.33/248.46 ms

vs scalar 137.44/290.51 ms at identical bytes inside the 5% budget (byte
ratios 1.027783/1.027797). TPC-H coverage moves from 6/22 to 7/22;
`general_sota` stays false.

## Remaining Unknowns

- Q10 customer/nation attributes (`c_name`, `n_name`, address/phone/comment)
  are a primary-key projection after the winning customer keys are known; they
  are checked from DuckDB's winning rows rather than stored in the encoded
  schema.
- Q10 is single-thread only; Q10 top-20 tie ordering uses descending atoms then
  ascending customer key, and the standard DuckDB rows agree on all measured
  data (no boundary tie occurred).
- Four-thread Q4/Q10/Q14/Q15 scenarios remain future coverage work; complete
  TPC-H coverage stays bounded at 7 of 22 with `general_sota=false`.
