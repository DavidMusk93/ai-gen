---
id: "0135"
title: "TPC-H Q2 argmin closure and complete 22-query coverage"
status: done
priority: P1
area: [tpch, coverage, q2, optimization-patterns, tla-ts]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Follow the 0134 auto-plan verdict extend_coverage(q2), add Q2 per-part European argmin closure with a bounded tla-ts model, and complete 22/22 TPC-H query coverage"
compat: "Adds Q2 exporter/kernel/compare_q2/tests, docs/models/q2-argmin-closure tla-ts receipts and rare_dimension_closure_count Q2 evidence; refreshes 46-scenario plus Parquet receipts; suite plan next_action moves from extend_coverage to optimize_or_measure."
---

# TPC-H Q2 argmin closure and complete 22-query coverage

## Summary

The 0134 suite model reported zero measured above-margin optimization
candidates and emitted `next_action=extend_coverage(q2)`, so this round adds
the final missing TPC-H query.

Q2's size-15 BRASS and European per-part minimum `ps_supplycost` argmin is
closed into deterministic winner keys; ties at the minimum emit every
winning supplier row.

The build side carries exact supplier account-balance cents plus packed
supplier-name, nation-name and manufacturer ranks alongside the part key;
generic COUNT keeps the winner rows and the formatter emits the exact

top-100 ordered by account balance descending, nation name, supplier name
and part key. Raw part, supplier, nation, region and partsupp Parquet
mirrors preserve the standard Q2 SQL oracle.

The round also sediments the argmin closure shape with a bounded `tla-ts`
model `docs/models/q2-argmin-closure`, six named mutations and generalized
`rare_dimension_closure_count` evidence in

`scripts/optimization_patterns.py`. Rule matches remain hypotheses separate
from measured candidates.

The refreshed suite has 46 scenarios and all 22 TPC-H queries represented
with complete semantics at SF1 and SF2 and zero unresolved.

The suite plan report is `general-tpch-sota` with general_sota=true and next
action `optimize_or_measure` (7 per-case patterns matched, 0 measured
above-margin candidates).

### Exploration 1 (accepted): per-part argmin closure with ties

- Export filters parts to `p_size = 15` and `p_type LIKE '%BRASS'`, restricts
  suppliers to `r_name = 'EUROPE'`, computes `MIN(ps_supplycost)` per part and
  keeps every partsupp row equal to that minimum, preserving ties. A
  deterministic `ROW_NUMBER() OVER (ORDER BY ps_partkey, ps_suppkey)` assigns
  the shared winner key used by the build and probe streams.
- Build columns pack three carried fields: exact account-balance cents,
  `s_name_rank * 200 + nation_rank * 8 + mfgr_rank`, and `p_partkey`. The
  formatter decodes the packed ranks, sorts by `(-acctbal_cents, nation_rank,
  name_rank, partkey)` and emits at most 100 tokens
  `acctbal_cents:name_rank:nation_rank:partkey:mfgr_rank`.
- Compare runs standard Q2 SQL over raw mirrors, derives independent
  supplier/nation/manufacturer rank maps from raw tables, verifies supplier
  address/phone/comment and part manufacturer consistency, and checks every
  ordered row plus the answer SHA-256.

### Exploration 2 (accepted): rare-dimension argmin evidence

- `rare_dimension_closure_count` now records Q2 alongside Q21 presence closure
  and Q20 nested threshold closure: sorted merge, zero predicates, join ratio at
  least 0.9, at most 1000 build rows and at least one carried column. Q2 has
  460/947 build and probe rows at SF1/SF2, all matching the rule's scalar facts.
- The rule remains a regime hypothesis only; it never enters
  `above_margin_candidates` and no optimization is promoted without a paired
  grid clearing the declared 1% margin.

### Exploration 3 (accepted): diverse tla-ts argmin model

- `docs/models/q2-argmin-closure/Q2ArgminClosure.tla` models four suppliers,
  three parts and seven partsupp pairs including a non-BRASS part, a non-size-15
  part, a non-European cheaper supplier, a tied minimum and output ordering.
- Positive configuration passes `TypeOK`, `OutputExact` and `TwoWinners`; six
  mutations dropping type or size filters, including non-Europe, picking the
  maximum cost, dropping a tied winner or breaking sort order violate
  `OutputExact` under `tla-ts` 0.0.24.

### Exploration 4 (accepted): complete coverage receipts and next action

- Export emits 460/947 winner build rows and matching winner probe rows for
  SF1/SF2; the generic sorted-merge COUNT kernel outputs exact 100-row top-100
  answers against standard DuckDB Q2 SQL over raw mirrors at both scales.
- The full 46-scenario suite and Parquet read/write receipts are refreshed at
  one source digest; with 22/22 complete TPC-H query shapes represented,
  auto-plan moves `next_action` from `extend_coverage` to
  `optimize_or_measure` with measured hardware-model providers.
  Q2 suite receipts are 0.011/0.022 ms vs DuckDB 12.673/19.028 ms (ratios 0.000905/0.001164); build rows 460/947, probe rows 460/947, answer rows 100/100, answer SHA-256 `5911228768fc233f183129553bcf6bdd92a6ad65d826a05bfce795907af1ff2d`/`a35dbfc6481864babbfaeff130e6b869fe29943f30594b12a2aebad7d10c675d`; all rows match the standard DuckDB Q2 SQL exactly.

## Architecture / Flow

```text
graph: flat
[raw part/supplier/nation/region/partsupp mirrors]
                         |
                         v
[export size-15 BRASS + Europe argmin with ties + deterministic winner keys]
                         |
                         v
[winner build with acctbal cents and packed name/nation/mfgr ranks + probe keys]
                         |
                         v
[generic sorted-merge COUNT + exact top-100 formatter]
                         |
  [type/size/Europe/argmax/tie/sort mutations -> counterexample]
```

## Code and receipt targets

| Target                                                         | Change                                                                            |
| -------------------------------------------------------------- | --------------------------------------------------------------------------------- |
| `scripts/export_tpch.py`                                       | Q2 argmin winner closure, packed build columns and raw five-table mirrors         |
| `src/aigen_join_bench.c`                                       | Q2 COUNT plan with three carried columns, top-100 decoding formatter and dispatch |
| `scripts/compare_q2.py` / `tests/test_compare_q2.py`           | Standard Q2 SQL oracle, rank/attribute mapping, parser and digest guards          |
| `scripts/optimization_patterns.py` / `tests/test_auto_plan.py` | Q2 argmin evidence in rare-dimension closure rule                                 |
| `docs/models/q2-argmin-closure/`                               | tla-ts argmin/tie/order model, six mutation configs, scope, README and results    |
| `docs/receipts/tpch-suite-q2-2026-12-22/`                      | Refreshed 46-scenario suite, manifest and model plan                              |
| `docs/receipts/parquet-q2-refresh-2026-12-22/`                 | Refreshed Parquet read/write receipts at the same digest                          |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools`, `test-suite-tools`; local `lint-docs`, `lint-public`,
  `code-lint` on changed source files and `mr-lint`.
- Changed-line coverage: 72/75 executable changed C lines (96.00%) in src/aigen_join_bench.c via gcov over the Q2 SF1/SF2 kernel passes, Q4 dispatch path plus the usage guard; Python guards pass.
- Q2 exact against standard DuckDB SQL at SF1/SF2; tla-ts positive and six
  mutation configurations pass/fail at their named invariants; suite zero
  unresolved and source digest bound; Parquet receipts refreshed.

## Decision log

| Observation                                                | Decision                                                                                                      |
| ---------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------- |
| 0134 auto-plan found zero >1% candidates and pointed to q2 | Extend Q2 coverage, completing 22/22 TPC-H query shapes                                                       |
| Q2 minimum cost can tie across suppliers for one part      | Export every min-cost row and preserve ties through deterministic winner keys                                 |
| Kernel build carries at most four i32 attributes           | Pack name/nation/manufacturer ranks into one carried column beside acctbal cents and partkey                  |
| Output has eight string/numeric attributes                 | Bind supplier strings to name rank, nation to nation rank and manufacturer to rank via raw mirrors in compare |
| All 22 queries are complete                                | Auto-plan next_action transitions to optimize_or_measure                                                      |

## Results

Refreshed suite at digest
`c53ff927ff0b820bd0a27002dda3bb909e1e2f3a670d3f38bf294a8b80ddc3fd`: 46
scenarios, zero unresolved, 22 complete queries, geometric-mean ratio

0.034731 (28.79x), 46 wins, worst 0.405425; auto-plan
claim=`general-tpch-sota` (general_sota=true),
next_action=`optimize_or_measure` with 44 scenarios carrying hardware

counters, 7 declarative pattern rules, 7 matched patterns, 1 candidate
hypotheses and 0 measured above-margin candidates.

Q2 suite receipts are 0.011/0.022 ms vs DuckDB 12.673/19.028 ms (ratios
0.000905/0.001164), groups 460/947, joined rows 460/947, exact answer rows
100/100, answer SHA-256

`5911228768fc233f183129553bcf6bdd92a6ad65d826a05bfce795907af1ff2d`/`a35dbfc6481864babbfaeff130e6b869fe29943f30594b12a2aebad7d10c675d`;
all rows match the standard DuckDB Q2 SQL exactly.

Parquet read receipts are 28.325/56.627 ms (ratios 0.233378/0.254695); write
compare are 122.119/256.171 ms (ratios 0.273359/0.284028).

## Remaining Unknowns

- All 22 TPC-H query shapes are now represented at SF1/SF2. The next iteration
  is driven by the suite model's `optimize_or_measure` providers rather than
  coverage extension; no above-margin candidate is currently measured.
- Q2 is single-thread and its export argmin closure is excluded from kernel
  timing; raw mirrors keep the independent SQL oracle.
- `rare_dimension_closure_count` reads scalar receipt facts only, not the
  semantic argmin shape or tie preservation.
- The tla-ts model is a bounded closure projection, not a proof of Parquet
  parsing, LLVM codegen, production-scale cardinalities or performance.
- Coverage is complete at 22 of 22 query shapes on the declared encoded suite;
  the suite claim is whatever auto-plan's source/host/coverage gates emit for
  this refresh.
