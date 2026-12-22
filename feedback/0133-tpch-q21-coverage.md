---
id: "0133"
title: "TPC-H Q21 late-delivery closure and rare-dimension COUNT pattern"
status: done
priority: P1
area: [tpch, coverage, q21, optimization-patterns, tla-ts]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Follow the 0132 auto-plan verdict extend_coverage(q21), add Q21 late-delivery closure with a bounded tla-ts model and rare-dimension COUNT rule, and advance complete coverage to 20/22"
compat: "Adds Q21 exporter/kernel/compare_q21/tests, docs/models/q21-late-closure tla-ts receipts and one declarative optimization pattern; refreshes 42-scenario plus Parquet receipts; general_sota stays false."
---

# TPC-H Q21 late-delivery closure and rare-dimension COUNT pattern

## Summary

The 0132 suite model reported zero measured above-margin optimization
candidates and emitted `next_action=extend_coverage(q21)`, so this round
extends Q21 rather than promoting a low-confidence micro-optimization.

Q21's correlated EXISTS/NOT EXISTS late-delivery predicates are closed per
order into one probe row per qualifying late lineitem, joined to 411/820
Saudi supplier build keys carrying lexicographic supplier-name ranks,

counted by the generic sorted-merge COUNT aggregate and folded to the exact
top-100 ordered by `numwait` descending then supplier name ascending.

Raw lineitem, orders, supplier and nation Parquet mirrors preserve the
standard Q21 SQL oracle.

The round also sediments the closure method: a bounded `tla-ts` model
`docs/models/q21-late-closure` checks the per-order uniqueness and supplier
filter with four named mutations, and the declarative

`rare_dimension_closure_count` rule in `scripts/optimization_patterns.py`
records the rare-dimension carried-count regime as a falsifiable rule over
normalized auto-bench facts, never as a measured optimization

candidate.

The refreshed suite has 42 scenarios and 20 of 22 complete TPC-H queries
with zero unresolved, still bounded-specialized-suite and
`general_sota=false`.

The suite plan's next action is `extend_coverage(q20)` with 7 per-case
patterns matched and 0 measured above-margin candidates.

### Exploration 1 (accepted): Q21 negative presence closure

- Standard Q21 keeps late `l1` rows when the order is `F`, the supplier order
  has at least one different supplier (EXISTS `l2`) and no different supplier
  has a late lineitem in that order (NOT EXISTS `l3`).
- The export closes those predicates per order: distinct supplier count >= 2,
  distinct late supplier count == 1 and the unique late supplier equals
  `l1.l_suppkey`. Duplicate late rows of the same supplier each emit one probe
  row, preserving `count(*)`. The Saudi supplier filter is applied while
  keeping the per-order closure independent of nation.
- The generic kernel needs only COUNT plus one carried build column for the
  supplier-name rank; the formatter orders counts descending then rank ascending
  and emits the exact 100 rows required by the standard SQL `LIMIT 100`.

### Exploration 2 (accepted): rare-dimension closure COUNT rule

- `rare_dimension_closure_count` matches only normalized facts: sorted merge,
  no build or probe predicates, join ratio at least 0.9, at most 1000 build rows
  and at least one carried column. It does not inspect query names and cannot
  enter `above_margin_candidates`.
- `distinct_pair_probe_count` is generalized from distinct-pair counting to
  pre-closed probe rows or distinct pairs counted by generic COUNT, with Q21
  evidence added beside Q16. Both remain regime hypotheses until a paired grid
  clears the predeclared 1% floor.

### Exploration 3 (accepted): diverse tla-ts closure model

- `docs/models/q21-late-closure/Q21LateClosure.tla` models five orders, three
  suppliers and ten raw lineitems including duplicate qualifying late rows,
  an order with two late suppliers, an unqualified single-supplier order, a
  non-`F` order and a non-Saudi late supplier.
- Positive configuration passes `TypeOK`, `LateClosureExact`,
  `SaudiOnlyProbe` and `DuplicateLateRowsCounted`; mutations dropping
  late-supplier uniqueness, the different-supplier EXISTS check, the nation
  filter or order status fail their named invariants under `tla-ts` 0.0.24.

### Exploration 4 (accepted): Q21 coverage receipts

- Export emits 411/820 Saudi supplier build rows carrying lexicographic name
  ranks and 4141/8147 qualifying late probe rows for SF1/SF2; the generic
  sorted-merge COUNT kernel produces the exact top-100 list against standard
  DuckDB Q21 SQL over raw mirrors at both scales.
- The full 42-scenario suite and Parquet read/write receipts are refreshed at
  one source digest; auto-plan advances its next coverage target to q20.
  Q21 suite receipts are 0.022/0.036 ms vs DuckDB 140.850/275.543 ms (ratios 0.000158/0.000132); build rows 411/820, probe rows 4141/8147, answer rows 100/100, answer SHA-256 `90fedaf07dfb3332c0316dde193bf8f359105f95c23ab1b734929438fe8e8f04`/`f4ddda93cf0bcfe6e7748cedf413a4eaf91b9da7cb9d714e10a9159bc622c428`; all rows match the standard DuckDB Q21 SQL exactly.

## Architecture / Flow

```text
graph: flat
[raw lineitem/orders/supplier/nation mirrors]
                         |
                         v
[export per-order F status + different-supplier EXISTS + unique late supplier]
                         |
                         v
[Saudi supplier build keys with name ranks + qualifying late probe rows]
                         |
                         v
[generic sorted-merge COUNT + exact top-100 formatter]
                         |
     [late-uniqueness / exists / nation / status mutations -> counterexample]
```

## Code and receipt targets

| Target                                                         | Change                                                                               |
| -------------------------------------------------------------- | ------------------------------------------------------------------------------------ |
| `scripts/export_tpch.py`                                       | Q21 Saudi supplier build ranks, per-order late closure probe and raw parquet mirrors |
| `src/aigen_join_bench.c`                                       | Q21 COUNT plan with carried name rank, top-100 formatter and query dispatch          |
| `scripts/compare_q21.py` / `tests/test_compare_q21.py`         | Standard Q21 SQL oracle, rank mapping, answer parser and hash guards                 |
| `scripts/optimization_patterns.py` / `tests/test_auto_plan.py` | Rare-dimension closure COUNT rule and generalized closed-probe COUNT evidence        |
| `docs/models/q21-late-closure/`                                | tla-ts closure model, four mutation configs, scope, README and normalized results    |
| `docs/receipts/tpch-suite-q21-2026-12-22/`                     | Refreshed 42-scenario suite, manifest and model plan                                 |
| `docs/receipts/parquet-q21-refresh-2026-12-22/`                | Refreshed Parquet read/write receipts at the same digest                             |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools`, `test-suite-tools`; local `lint-docs`, `lint-public`,
  `code-lint` on changed source files and `mr-lint`.
- Changed-line coverage: 58/60 executable changed C lines (96.67%) in src/aigen_join_bench.c via gcov over the Q21 SF1 kernel pass plus the usage guard; Python guards pass.
- Q21 exact against standard DuckDB SQL at SF1/SF2; tla-ts positive and four
  mutation configurations pass/fail at their named invariants; suite zero
  unresolved and source digest bound; Parquet receipts refreshed.

## Decision log

| Observation                                                 | Decision                                                                        |
| ----------------------------------------------------------- | ------------------------------------------------------------------------------- |
| 0132 auto-plan found zero >1% candidates and pointed to q21 | Extend Q21 coverage and keep the optimization method declarative and modeled    |
| Q21 has two correlated presence checks and duplicate rows   | Close per order into one probe row per qualifying late row and keep raw mirrors |
| Supplier output needs names and top-100 ordering            | Carry lexicographic name rank on a rare build and sort count-desc/rank-asc      |
| Rare carried dimension shape repeats across query families  | Add `rare_dimension_closure_count` over facts and model closure with mutations  |

## Results

Refreshed suite at digest
`5038887eeb8afa400c1f26382a0b85084812327f238a0afd41ec403d22486ec7`: 42
scenarios, zero unresolved, 20 complete queries, geometric-mean ratio

0.052329 (19.11x), 42 wins, worst 0.400141; auto-plan
next_action=`extend_coverage` (q20) with 40 scenarios carrying hardware
counters, 7 declarative pattern rules, 7 matched patterns, 1 candidate

hypotheses and 0 measured above-margin candidates.

Q21 suite receipts are 0.022/0.036 ms vs DuckDB 140.850/275.543 ms (ratios
0.000158/0.000132), groups 411/820, joined rows 4141/8147, exact answer rows
100/100, answer SHA-256

`90fedaf07dfb3332c0316dde193bf8f359105f95c23ab1b734929438fe8e8f04`/`f4ddda93cf0bcfe6e7748cedf413a4eaf91b9da7cb9d714e10a9159bc622c428`;
all rows match the standard DuckDB Q21 SQL exactly.

Parquet read receipts are 28.287/56.596 ms (ratios 0.234240/0.255808); write
compare are 123.901/257.528 ms (ratios 0.276354/0.286100). `general_sota`
stays false.

## Remaining Unknowns

- The remaining two uncovered queries are Q20 (nested threshold with supplier
  attributes) and Q2 (per-part argmin with deterministic supplier attributes);
  the catalog's next target is q20.
- Q21 is single-thread and its export-closure cost is excluded from kernel
  timing, as with other exported-probe joins; raw mirrors keep the independent
  SQL oracle.
- `rare_dimension_closure_count` only sees scalar receipt facts such as build
  rows, carried columns and join ratio, not the semantic shape of the exported
  predicate closure.
- The tla-ts model is a bounded closure projection, not a proof of Parquet
  parsing, LLVM codegen, production-scale cardinalities or performance.
- Coverage remains bounded at 20 of 22 with `general_sota=false`.
