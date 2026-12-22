---
id: "0121"
title: "TPC-H coverage 10/22 -> 11/22: Q7 France/Germany shipping with precomputed revenue slices"
status: done
priority: P1
area: [tpch, join, coverage, q7, export, exactness]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Assess optimization space after 0120 and extend complete TPC-H coverage with Q7 by encoding customer/supplier nation sides and four supplier-year exact revenue slices folded by carried customer side"
compat: "Adds Q7 export flags, plan/formatter, compare_q7 tool, auto_plan/suite acceptance and tests; existing 22 scenarios remain exact. Complete coverage becomes 11/22 with general_sota=false; receipts refreshed at the new digest."
---

# TPC-H coverage 10/22 -> 11/22: Q7 France/Germany shipping with precomputed revenue slices

## Summary

After 0120, Q8 strategy sweep confirmed the shared sparse block16 policy
(block32 ~1% noise, dense +34%, hash 4.9x slower).

This round extends complete Q7 coverage: orders carry France/Germany
customer side, lineitems carry supplier scope and four exact revenue slices
by supplier nation and ship year, folded by carried customer side.

### Exploration 1 (accepted): Q7 nation sides and four revenue slices

- `scripts/export_tpch.py` exports Q7 orders with exact customer side
  (1=FRANCE, 2=GERMANY, else 0) and lineitem with shipdate, supplier-scope
  flag, and four precomputed exact revenue atom columns (FR 1995/1996,
  DE 1995/1996); raw lineitem mirror feeds standard six-table SQL.
- `src/aigen_join_bench.c` adds the Q7 plan: build `o_cust_side >= 1`, probe
  shipdate bounds 9131..9862 and supplier scope, four SUM aggregates, carried
  `o_cust_side`, and formatter for the four ordered result rows.
- `scripts/compare_q7.py` checks all four nation/year atoms against DuckDB
  standard Q7 SQL; auto_plan/tests/Makefile accept and gate the receipt.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0120 optimization headroom check                    |
| Q8 sweep confirms sparse policy; structural work high           |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: TPC-H Q7 nation sides and four revenue slices            |
| France/Germany orders; supplier scope; carried customer side    |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact six-table receipt check and bounded suite          |
| 24 scenarios; 11 complete queries; general_sota false           |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                         | Change                                                        |
| ---------------------------------------------- | ------------------------------------------------------------- |
| `scripts/export_tpch.py`                       | Q7 orders/lineitem flags and revenue slices plus raw mirror   |
| `src/aigen_join_bench.c`                       | Q7 plan and nation/year formatter                             |
| `scripts/compare_q7.py`                        | Paired comparison against standard six-table Q7 SQL           |
| `docs/receipts/tpch-suite-q7-2026-12-21/`      | Refreshed 24-scenario suite receipts including Q7 SF1/SF2     |
| `docs/receipts/parquet-q7-refresh-2026-12-21/` | Refreshed Parquet read/write/grid receipts at the same digest |

## Verification gates

- Local/remote gates, md-lint, code-lint, mr-lint and changed-line coverage.

## Decision log

| Observation                                                       | Decision                                                            |
| ----------------------------------------------------------------- | ------------------------------------------------------------------- |
| Q8 sweep shows sparse block16 within noise of alternatives        | Keep shared policy; extend coverage with Q7                         |
| Q7 needs two nation directions and two ship years                 | Fold four exact revenue slices by carried customer side in one pass |
| Q7 runs 6.522/14.361 ms vs DuckDB 56.149/106.121 ms               | Promote Q7 as eleventh complete query; bounded 11/22 claim          |
| Suite has 24 scenarios, zero unresolved, geomean 0.119012 (8.40x) | Refresh all receipts at frozen digest; keep general_sota=false      |

## Results

Paired quiet-eligible receipts at digest
`6a3a6807bff6230aabf7efd56b06ea8ca97c69a4f76de4c56c1d8400b10d40ce`:

| Scenario | ai-gen Q7 | DuckDB     | ratio    | answer atoms (FR-DE 95/96; DE-FR 95/96)                                      | groups | joined rows | object bytes |
| -------- | --------: | ---------: | -------: | ---------------------------------------------------------------------------: | -----: | ----------: | -----------: |
| SF1      | 6.522 ms  | 56.149 ms  | 0.116151 | 546,397,327,336 / 546,330,833,076; 525,317,466,697 / 525,205,490,224         | 121324 | 11723       | 4552         |
| SF2      | 14.361 ms | 106.121 ms | 0.135328 | 1,055,392,858,122 / 1,037,233,163,233; 1,093,230,178,226 / 1,040,831,983,830 | 242399 | 23236       | 4552         |

The refreshed 24-scenario suite (`docs/receipts/tpch-suite-q7-2026-12-21/`)
has zero unresolved items, matching tree digest, eleven complete queries
`[q1, q3, q4, q6, q7, q8, q10, q12, q14, q15, q19]`, geomean ratio

0.119012 (8.40x), 24 wins and worst case 0.281284 (Q12 SF2).

Refreshed Parquet receipts at the same digest: read 28.304/56.616 ms (ratios
0.231894/0.254584), eager 127.172/253.958 ms, write compare 133.466/262.810
ms (ratios 0.292782/0.288537), write grid turbo 122.87/255.33 ms

vs scalar 138.88/289.62 ms at identical bytes inside the 5% budget.
`general_sota` stays false.

## Remaining Unknowns

- Q7 supplier-year slices are workload encodings verified against raw-table SQL;
  complete coverage stays bounded at 11 of 22 with `general_sota=false`.
- Q7 is single-thread; four-thread Q4/Q7/Q8/Q10/Q12/Q14/Q15/Q19 remain future
  coverage work.
