---
id: "0134"
title: "TPC-H Q20 strict threshold closure and tla-ts threshold model"
status: done
priority: P1
area: [tpch, coverage, q20, optimization-patterns, tla-ts]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Follow the 0133 auto-plan verdict extend_coverage(q20), add Q20 nested forest/strict 1994 quantity threshold closure with a bounded tla-ts model, and advance complete coverage to 21/22"
compat: "Adds Q20 exporter/kernel/compare_q20/tests, docs/models/q20-threshold-closure tla-ts receipts and rare_dimension_closure_count Q20 evidence; refreshes 44-scenario plus Parquet receipts; general_sota stays false."
---

# TPC-H Q20 strict threshold closure and tla-ts threshold model

## Summary

The 0133 suite model reported zero measured above-margin optimization
candidates and emitted `next_action=extend_coverage(q20)`, so this round
extends Q20 rather than promoting a low-confidence micro-optimization.

Q20's nested `forest%` part filter and `ps_availqty > 0.5 * sum(l_quantity)`
threshold over 1994 lineitems are closed into distinct qualifying supplier
keys.

The kernel joins those keys to 412/818 Canadian supplier build rows carrying
lexicographic supplier-name and supplier-address ranks, counts membership
with the generic sorted-merge COUNT aggregate, and the formatter

emits exact `name_rank:address_rank` rows ordered by supplier name. Raw
part, supplier, nation, partsupp and lineitem Parquet mirrors preserve the
standard Q20 SQL oracle.

The round sediments the threshold closure shape with a bounded `tla-ts`
model `docs/models/q20-threshold-closure`, four named mutations and
generalized `rare_dimension_closure_count` evidence in

`scripts/optimization_patterns.py`. Rule matches remain hypotheses separate
from measured candidates.

The refreshed suite has 44 scenarios and 21 of 22 complete TPC-H queries
with zero unresolved, still bounded-specialized-suite and
`general_sota=false`.

The suite plan's next action is `extend_coverage(q2)` with 7 per-case
patterns matched and 0 measured above-margin candidates.

### Exploration 1 (accepted): exact nested threshold closure

- The threshold is evaluated exactly in integer cents:
  `200 * ps_availqty > sum(round(l_quantity * 100))` for lineitems in
  `[1994-01-01, 1995-01-01)` at the same `(l_partkey, l_suppkey)`. This is
  algebraically equivalent to the standard strict `ps_availqty > 0.5 * sum`
  and avoids decimal rounding drift; the inner join drops partsupp pairs with
  no 1994 lineitems, matching the SQL NULL comparison.
- Export applies the forest part filter, the 1994 window, the strict threshold
  and the Canadian supplier filter, then emits each qualifying supplier key
  once (`SELECT DISTINCT`). The generic COUNT produces one match per qualifying
  supplier; the formatter filters count > 0 and emits rows sorted by the carried
  name rank with the carried address rank beside it.
- Raw mirrors retain `p_partkey,p_name`, `s_suppkey,s_name,s_address,
  s_nationkey`, `n_nationkey,n_name`, `ps_partkey,ps_suppkey,ps_availqty` and
  `l_partkey,l_suppkey,l_shipdate,l_quantity` for the standard DuckDB Q20 SQL.

### Exploration 2 (accepted): rare-dimension carried closure rule

- `rare_dimension_closure_count` now covers both Q21 presence closure and Q20
  nested threshold membership closure: sorted merge, zero predicates, join
  ratio at least 0.9, at most 1000 build rows and at least one carried column.
  It reads normalized auto-bench facts only and cannot enter
  `above_margin_candidates`.
- `carried_attribute_fold` already records Q20's carried output ranks; Q20
  adds no candidate hypothesis and no measured above-margin optimization.

### Exploration 3 (accepted): diverse tla-ts threshold model

- `docs/models/q20-threshold-closure/Q20ThresholdClosure.tla` models five
  suppliers, three parts and five partsupp pairs including the strict equality
  boundary, a non-forest qualifying pair, a 1995-sensitive pair and a
  non-Canadian qualifying supplier.
- Positive configuration passes `TypeOK`, `OutputExact`, `ProbeKeysAreCanada`
  and `TwoQualifyingSuppliers`; mutations dropping the forest filter, using
  `>=` at the boundary, including 1995 quantities or dropping the Canada probe
  filter violate their named invariants under `tla-ts` 0.0.24.

### Exploration 4 (accepted): Q20 coverage receipts

- Export emits 412/818 Canadian supplier build rows and 186/367 distinct
  qualifying supplier probe rows for SF1/SF2; the generic sorted-merge COUNT
  kernel outputs exact 186/367 `name_rank:address_rank` rows against standard
  DuckDB Q20 SQL over raw mirrors at both scales.
- The full 44-scenario suite and Parquet read/write receipts are refreshed at
  one source digest; auto-plan advances its next coverage target to q2.
  Q20 suite receipts are 0.011/0.020 ms vs DuckDB 49.654/100.265 ms (ratios 0.000218/0.000204); build rows 412/818, probe rows 186/367, answer rows 186/367, answer SHA-256 `2b5d44f8ea7a420224f762e8d5d73d579cca3c0f37aacd5680616aebd603548b`/`6626785ca8db0a4f016a660056a162611c59b7ec6789a04a341d8493cdde4cc2`; all rows match the standard DuckDB Q20 SQL exactly.

## Architecture / Flow

```text
graph: flat
[raw part/supplier/nation/partsupp/lineitem mirrors]
                         |
                         v
[export forest part + 1994 quantity window + strict 200*availqty > qty_cents]
                         |
                         v
[Canadian supplier build with name/address ranks + distinct qualifying keys]
                         |
                         v
[generic sorted-merge COUNT + exact name_rank:address_rank formatter]
                         |
  [forest / threshold-equality / 1995 / Canada mutations -> counterexample]
```

## Code and receipt targets

| Target                                                         | Change                                                                                |
| -------------------------------------------------------------- | ------------------------------------------------------------------------------------- |
| `scripts/export_tpch.py`                                       | Q20 Canadian supplier ranks, exact threshold closure probe and raw five-table mirrors |
| `src/aigen_join_bench.c`                                       | Q20 COUNT plan with carried name/address ranks, ordered formatter and query dispatch  |
| `scripts/compare_q20.py` / `tests/test_compare_q20.py`         | Standard Q20 SQL oracle, rank mapping, answer parser and digest guards                |
| `scripts/optimization_patterns.py` / `tests/test_auto_plan.py` | Q20 evidence and generalized rare-dimension threshold/presence closure rule           |
| `docs/models/q20-threshold-closure/`                           | tla-ts threshold closure model, four mutation configs, scope, README and results      |
| `docs/receipts/tpch-suite-q20-2026-12-22/`                     | Refreshed 44-scenario suite, manifest and model plan                                  |
| `docs/receipts/parquet-q20-refresh-2026-12-22/`                | Refreshed Parquet read/write receipts at the same digest                              |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools`, `test-suite-tools`; local `lint-docs`, `lint-public`,
  `code-lint` on changed source files and `mr-lint`.
- Changed-line coverage: 55/55 executable changed C lines (100.00%) in src/aigen_join_bench.c via gcov over the Q20 SF1 kernel pass plus the usage guard; Python guards pass.
- Q20 exact against standard DuckDB SQL at SF1/SF2; tla-ts positive and four
  mutation configurations pass/fail at their named invariants; suite zero
  unresolved and source digest bound; Parquet receipts refreshed.

## Decision log

| Observation                                                 | Decision                                                                              |
| ----------------------------------------------------------- | ------------------------------------------------------------------------------------- |
| 0133 auto-plan found zero >1% candidates and pointed to q20 | Extend Q20 coverage while sedimenting the nested threshold closure model              |
| The standard threshold is strict at the equality boundary   | Compare exact integer cents with `200*availqty > qty_cents` and model `>=` mutation   |
| Supplier output needs name and address strings              | Carry deterministic name and address ranks on a rare Canadian build and order by name |
| Q20 emits distinct qualifying supplier membership           | Export DISTINCT supplier keys so generic COUNT keeps each qualifying supplier once    |

## Results

Refreshed suite at digest
`625abc4ed0d108d0b04d251e0f0da2a157ae36333ff5a41baddd32716c3b96b3`: 44
scenarios, zero unresolved, 21 complete queries, geometric-mean ratio

0.040826 (24.49x), 44 wins, worst 0.404552; auto-plan
next_action=`extend_coverage` (q2) with 42 scenarios carrying hardware
counters, 7 declarative pattern rules, 7 matched patterns, 1 candidate

hypotheses and 0 measured above-margin candidates.

Q20 suite receipts are 0.011/0.020 ms vs DuckDB 49.654/100.265 ms (ratios
0.000218/0.000204), groups 412/818, joined rows 186/367, exact answer rows
186/367, answer SHA-256

`2b5d44f8ea7a420224f762e8d5d73d579cca3c0f37aacd5680616aebd603548b`/`6626785ca8db0a4f016a660056a162611c59b7ec6789a04a341d8493cdde4cc2`;
all rows match the standard DuckDB Q20 SQL exactly.

Parquet read receipts are 28.368/56.674 ms (ratios 0.231691/0.254760); write
compare are 123.749/254.447 ms (ratios 0.277638/0.280788). `general_sota`
stays false.

## Remaining Unknowns

- Only Q2 remains uncovered: per-part minimum-cost supplier argmin with
  deterministic supplier attributes; the catalog's next target is q2.
- Q20 is single-thread and its export-closure cost is excluded from kernel
  timing, as with other exported-probe joins; raw mirrors keep the independent
  SQL oracle.
- `rare_dimension_closure_count` reads scalar receipt facts only, not the
  semantic shape of the nested part/threshold closure.
- The tla-ts model is a bounded closure projection, not a proof of Parquet
  parsing, LLVM codegen, production-scale cardinalities or performance.
- Coverage remains bounded at 21 of 22 with `general_sota=false`.
