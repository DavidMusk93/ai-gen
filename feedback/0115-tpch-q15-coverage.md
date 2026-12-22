---
id: "0115"
title: "TPC-H coverage 5/22 -> 6/22: complete Q15 supplier revenue join with exact atoms"
status: done
priority: P1
area: [tpch, join, coverage, q15, export, exactness, methodology]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Assess remaining Q4/Q14 optimization space, then extend the bounded TPC-H suite with complete Q15 revenue-view and winner supplier scenarios at SF1/SF2"
compat: "Adds Q15 supplier/lineitem export flags, join benchmark plan and winner formatter, compare_q15 receipt tool, auto_plan/suite acceptance and tests; existing Q1/Q3/Q4/Q6/Q14 scenarios remain exact. Complete coverage becomes 6/22 with general_sota=false; receipts refreshed at the new source digest."
---

# TPC-H coverage 5/22 -> 6/22: complete Q15 supplier revenue join with exact atoms

## Summary

Motivation: after 0114 tuned sparse skip paths by probe predicate shape, the
remaining Q4/Q14 micro-headroom is narrow: selectivity admission, block
width, binary tail and target codegen are already chosen from

validated layout shape; further gains would need structural layout/scan
changes with low expected return.

We therefore expanded complete TPC-H scenario coverage instead, adding Q15:
the lineitem revenue view over 1996-01-01..1996-04-01 grouped by supplier,
joined to the supplier dimension, and folded to the maximum-revenue

supplier ordered by `s_suppkey`.

### Exploration 1 (accepted): complete Q15 supplier revenue join

- `scripts/export_tpch.py` adds Q15 supplier/lineitem exports:
  `q15_supplier(s_suppkey)` clustered by suppkey and
  `q15_lineitem(l_suppkey, l_shipdate, l_extendedprice, l_discount)` clustered
  by suppkey with `rowid` tie-break, storing price cents and discount percent so
  `price * (100 - percent)` equals `extendedprice * (1 - discount)` scaled by
  10000 in exact integer-valued f64 atoms. Parquet mirrors keep raw supplier
  attributes and raw price/discount doubles for the standard DuckDB DECIMAL
  query.
- `src/aigen_join_bench.c` adds a `q15` plan: dense build key `s_suppkey`,
  probe key `l_suppkey`, two scalar i32 shipdate bounds 9496..9587, SUM
  `l_extendedprice * (100 - l_discount)`, and a formatter that folds
  supplier-keyed groups to the minimum-key maximum-revenue winner `key:atoms`.
- `scripts/compare_q15.py` pairs the kernel against DuckDB's standard Q15 CTE
  (`revenue0`, `max(total_revenue)`, supplier join, `ORDER BY s_suppkey`) with
  exact DECIMAL arithmetic and validates the winning supplier key, revenue atom
  and key-determined supplier attribute projection. `scripts/auto_plan.py` and
  tests accept and validate `compare_q15` receipts.

### Exploration 2 (rejected/neutral): Q15 dense-path alternatives

- Forced hash join (`AIGEN_JOIN_HASH=1`) measured 34.7 ms kernel SF1 and emitted
  `0:0` instead of the reference winner, failing exactness; sorted merge stays
  admitted for the clustered ordered inputs and the diagnostic is rejected.
- Forcing the sparse skip-block16 override (`AIGEN_SKIP_BLOCK=1`) on Q15 gave
  10.9 vs 11.3 ms SF1 and 23.1 vs 23.5 ms SF2 in quick unpaired runs (~2%), while
  the same override did not improve dense Q14 single-pass (12.38 vs 12.27 ms SF1,
  25.04 vs 24.68 ms SF2). The gain is shape-specific and near noise, so the
  shared dense fused sorted-merge policy remains unchanged.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: optimization headroom check                              |
| Q4/Q14 sparse shape tuned; structural work stays low-return     |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: TPC-H coverage extension                                 |
| Q15 supplier + lineitem revenue view -> winner supplier         |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact receipt and suite evidence                         |
| DECIMAL atoms; sorted merge; suite coverage 5/22 -> 6/22        |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                            | Change                                                                   |
| ------------------------------------------------- | ------------------------------------------------------------------------ |
| `scripts/export_tpch.py`                          | Q15 supplier/lineitem binary and Parquet exports with clustered ordering |
| `src/aigen_join_bench.c`                          | Q15 plan, query validation and winner answer formatter                   |
| `scripts/compare_q15.py`                          | Paired standard-Q15 DuckDB comparison with exact atoms and winner checks |
| `scripts/auto_plan.py`, `tests/test_auto_plan.py` | Accept and validate `compare_q15` suite scenarios                        |
| `tests/test_compare_q15.py`                       | Answer parser, DECIMAL atom and standard-query guards                    |
| `docs/receipts/tpch-suite-q15-2026-12-21/`        | Refreshed suite receipts including Q15 SF1/SF2                           |
| `docs/receipts/parquet-q15-refresh-2026-12-21/`   | Refreshed Parquet read/write/grid receipts at the same digest            |

## Verification gates

- Local/remote `make test`, `make test-lane`, `make test-asan`,
  `make test-filc`, flow/parquet/suite/q6 tools, `check-policy`,
  `make lint-docs`, `scripts/check-public-tree.py`, code-lint and mr-lint.
- Refreshed paired receipts and 14-scenario suite at the new source digest.

## Decision log

| Observation                                                                 | Decision                                                                   |
| --------------------------------------------------------------------------- | -------------------------------------------------------------------------- |
| Remaining Q4/Q14 sparse tuning is narrow; Q15 adds a distinct density shape | Extend complete TPC-H coverage with Q15 instead of low-return micro-tuning |
| Q15 dense fused sorted merge is exact and beats DuckDB by 4.09x/4.14x       | Admit Q15 SF1/SF2 single-thread scenarios in the bounded suite             |
| Forced hash diagnostic fails Q15 exactness at 34.7 ms SF1                   | Reject hash diagnostic; keep sorted-merge admission for clustered inputs   |
| Skip-block16 override is ~2% variable on Q15 and slower on dense Q14 single | Keep shared dense fused path; record neutral/negative exploration          |
| Suite gains a sixth complete query with zero unresolved items               | Claim remains bounded-specialized-suite, `general_sota=false` (6/22)       |

## Results

Paired quiet-eligible receipts at digest
`9347b9265bf7639ae339bf1846ca81efe24c3e84cbcf898433c57174e8a0e386`:

| Scenario | ai-gen Q15 | DuckDB    | ratio    | winner key | revenue atoms  | groups | joined rows |
| -------- | ---------: | --------: | -------: | ---------: | -------------: | -----: | ----------: |
| SF1      | 10.381 ms  | 42.484 ms | 0.244359 | 8449       | 17,726,272,087 | 10000  | 225,954     |
| SF2      | 19.983 ms  | 82.649 ms | 0.241786 | 1795       | 19,952,492,866 | 20000  | 451,990     |

Q15 winner keys, scale-10000 revenue atoms and key-determined supplier
attributes match DuckDB exact DECIMAL arithmetic on both scales
(`compare-q15-sf1/2.json`); kernel groups match the reference oracle with

zero mismatches and 2648 object bytes.

The refreshed 14-scenario suite (`docs/receipts/tpch-suite-q15-2026-12-21/`)
has zero unresolved items, matching tree digest, six complete queries
`[q1, q14, q15, q3, q4, q6]`, geomean ratio 0.128997 (7.75x), 14 wins

and worst case 0.244359 (Q15 SF1); the geomean increase versus 0114 reflects
adding the slower Q15 scenarios rather than regression.

Refreshed Parquet receipts at the same digest: read 28.270/56.623 ms (ratios
0.234273/0.255888), eager 127.051/254.312 ms, write compare 122.029/249.142
ms (ratios 0.275041/0.277627), write grid turbo 122.57/253.57 ms

vs scalar 136.81/285.71 ms at identical bytes inside the 5% budget (byte
ratios 1.027783/1.027797). TPC-H coverage moves from 5/22 to 6/22;
`general_sota` stays false.

## Remaining Unknowns

- Q15 attributes (`s_name`, `s_address`, `s_phone`) are a primary-key projection
  after the winning supplier is known; they are checked from DuckDB's winning
  row rather than stored in the encoded schema.
- Q15 is single-thread only; a semi-aware/parallel grid answer formatter for
  Q15 and four-thread Q4/Q14 remain future coverage work.
- Q12/Q18/Q19 shapes remain blocked by two-pass cost, output/string columns or
  OR/IN predicate semantics; complete TPC-H coverage stays bounded at 6 of 22
  with `general_sota=false`.
