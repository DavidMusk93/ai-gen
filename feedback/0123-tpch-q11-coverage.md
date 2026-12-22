---
id: "0123"
title: "TPC-H coverage 12/22 -> 13/22: Q11 global threshold fold with dense part build and full value ordering"
status: done
priority: P1
area: [tpch, join, coverage, q11, threshold, exactness]
created: 2026-12-21
updated: 2026-12-21
target_gain: "Assess optimization headroom after 0122 and extend complete TPC-H coverage with Q11 dense part build, GERMANY-supplier value flag, exact global 0.0001 threshold fold and full descending output"
compat: "Adds Q11 exports/plan/formatter/compare_q11 and tests; answer buffers grow to 65536 for full result lists; coverage becomes 13/22 bounded with general_sota=false and refreshed 28-scenario plus Parquet receipts."
---

# TPC-H coverage 12/22 -> 13/22: Q11 global threshold fold with dense part build and full value ordering

## Summary

After 0122, shared sparse policy remains unchanged: the previous Q8 sweep
put block32 within noise and dense/hash/native alternatives behind, and this
round's Q18/Q12 diagnostic variants found no shared-policy gain

above the predeclared 1% floor.

This round extends complete Q11 coverage with a dense full-part build, a
Germany-supplier partsupp value probe, exact value atoms, an exact integer
0.0001 global threshold and full descending output.

### Exploration 1 (accepted): headroom check before structural coverage

- Q18 SF1 diagnostic over 3 alternating runs with repeats 3: default dense
  path 35.281 ms; forced sparse block 42.102 ms (+19.3%); legacy layout
  36.181 ms (+2.6%); forced hash 2.821 ms but `mismatched_groups=2` so it is
  invalid and cannot be promoted.
- Q12 SF1 diagnostic: default sparse block32 32.525 ms; sparse block override
  32.546 ms (+0.1%, noise); legacy layout 33.966 ms (+4.4%); forced hash
  59.927 ms (+84.3%). No shared policy change is justified; the model notes
  per-row group RMW in sorted merge as a future single-variable candidate
  rather than mixing it into this coverage round. Diagnostic medians are
  archived at `docs/receipts/join-headroom-diagnostic-2026-12-21.json`.

### Exploration 2 (accepted): Q11 dense part build and global threshold fold

- Data facts: SF1 has 200,000 parts and 800,000 partsupp rows; 31,680
  partsupp rows belong to German suppliers across 29,818 distinct parts,
  total value 78,741,031,094.05 dollars, and 1,048 parts clear the 0.0001
  global threshold. SF2 has 400,000 parts and 1,600,000 partsupp rows;
  64,320 German rows total 160,030,858,703.67 dollars, and only 10 parts
  clear the doubled threshold because per-part values stay comparable while
  the global total scales with part count.
- `scripts/export_tpch.py` exports full part keys plus partsupp clustered by
  `ps_partkey, ps_suppkey` with `ps_german` and exact scale-100
  `ps_value_atoms`; raw partsupp, supplier and nation Parquet mirrors feed
  DuckDB standard three-table SQL.
- `src/aigen_join_bench.c` adds `q11_plan` (probe predicate `ps_german == 1`,
  one SUM, no carried columns), two-pass formatter computing global total,
  exact integer threshold `value_atoms * 10000 > total`, value-descending
  sort with partkey tie-break, and 65,536-byte answer buffers.
- `scripts/compare_q11.py` parses `partkey:value_atoms` tokens and compares
  every row in order against DuckDB; SF1 returns 1,048 rows and SF2 returns
  10 rows, both exact with zero mismatched groups and no tied values.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: post-0122 optimization headroom check                    |
| Q18/Q12 diagnostic variants show no shared-policy gain          |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: TPC-H Q11 dense part build and global threshold          |
| GERMANY flag; exact value atoms; descending full output         |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: exact Q11 receipt check and bounded suite                |
| 28 scenarios; 13 complete queries; general_sota false           |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                 | Change                                                        |
| ------------------------------------------------------ | ------------------------------------------------------------- |
| `scripts/export_tpch.py`                               | Q11 part, partsupp flag/value atoms and raw Parquet mirrors   |
| `src/aigen_join_bench.c`                               | Q11 plan/formatter and 65536-byte answer buffers              |
| `scripts/compare_q11.py`                               | paired comparison against standard Q11 SQL                    |
| `tests/test_compare_q11.py`, `tests/test_auto_plan.py` | parser and suite guards                                       |
| `Makefile`                                             | suite tool test and docs index entry                          |
| `docs/receipts/tpch-suite-q11-2026-12-21/`             | refreshed 28-scenario suite receipts including Q11 SF1/SF2    |
| `docs/receipts/parquet-q11-refresh-2026-12-21/`        | refreshed Parquet read/write/grid receipts at the same digest |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools` and `test-suite-tools`; local `lint-docs`, `lint-public`,
  `code-lint` and `mr-lint`; changed-line coverage 71/75 executable changed lines (94.67%) in src/aigen_join_bench.c via gcov over Q11 SF1/SF2, invalid-customer and synthetic tie/zero/no-supplier runs.

## Decision log

| Observation                                                                           | Decision                                                                     |
| ------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| Q18/Q12 diagnostics show no shared policy gain above 1%                               | Keep shared policy; extend coverage with Q11                                 |
| Q11 total scales from 78.7B to 160.0B dollars while output drops from 1048 to 10 rows | Encode exact global threshold in formatter, never assume fixed output count  |
| Q11 runs 2.770/6.772 ms vs DuckDB 11.492/16.639 ms                                    | Promote Q11 as thirteenth complete query with capacity 524288 at both scales |
| Suite has 28 scenarios, zero unresolved, geomean 0.132345 (7.56x)                     | Refresh all receipts at frozen digest; keep general_sota=false               |

## Results

Paired quiet-eligible receipts at digest
`c295caf0f1f6affbc1618a504eaf9ed30aaa7db54d7c619a1c9badad711d5adc`:

| Scenario | ai-gen Q11 | DuckDB    | ratio    | speedup | rows | groups | joined rows | object bytes |
| -------- | ---------: | --------: | -------: | ------: | ---: | -----: | ----------: | -----------: |
| SF1      | 2.770 ms   | 11.492 ms | 0.241068 | 4.15x   | 1048 | 200000 | 31680       | 1952         |
| SF2      | 6.772 ms   | 16.639 ms | 0.407009 | 2.46x   | 10   | 400000 | 64320       | 1952         |

The refreshed 28-scenario suite (`docs/receipts/tpch-suite-q11-2026-12-21/`)
has zero unresolved items, matching tree digest, thirteen complete queries
`[q1, q10, q11, q12, q14, q15, q18, q19, q3, q4, q6, q7, q8]`,

geomean ratio 0.132345 (7.56x), 28 wins and worst case 0.407009.

Refreshed Parquet receipts at the same digest: read 28.251/56.615 ms (ratios
0.235024/0.251308), eager 127.182/254.538 ms, write compare 124.910/255.369
ms (ratios 0.279373/0.281636), write grid turbo 120.97/252.22 ms

vs scalar 137.83/284.03 ms at identical bytes inside the 5% budget.
`general_sota` stays false.

## Remaining Unknowns

- Q11 derived supplier flag and value atoms are verified against raw-table
  SQL; complete coverage stays bounded at 13 of 22 with `general_sota=false`.
- Q11 is single-thread; four-thread Q4/Q7/Q8/Q10/Q11/Q12/Q14/Q15/Q18/Q19
  remain future coverage work.
- Deferred per-group accumulation in sorted merge is a modeled future lever
  (6M probe rows across 1.5M groups in Q18) requiring its own paired candidate.
