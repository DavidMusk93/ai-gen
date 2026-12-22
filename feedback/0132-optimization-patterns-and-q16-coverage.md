---
id: "0132"
title: "Optimization patterns and formal admission diversity, plus TPC-H Q16 coverage"
status: done
priority: P1
area: [optimization-patterns, tla-ts, tpch, coverage, q16, methodology]
created: 2026-12-22
updated: 2026-12-22
target_gain: "Make per-case optimization rules and formal models durable project assets while following the 0131 auto-plan verdict extend_coverage(q16), adding Q16 distinct-pair closure and advancing coverage to 19/22"
compat: "Adds declarative optimization_patterns catalog and auto-plan plan field, tla-ts optimization-admission and q16-distinct models with mutation receipts, Q16 exporter/kernel/compare_q16/tests, and refreshed 40-scenario plus Parquet receipts; general_sota stays false."
---

# Optimization patterns, tla-ts admission models, and Q16 coverage

## Summary

The 0131 suite model has zero above-margin optimization candidates and emits
`next_action=extend_coverage(q16)`, so this round extends Q16 rather than
forcing a low-confidence micro-optimization.

It also makes the optimization method durable:
`scripts/optimization_patterns.py` stores declarative per-case rules over
normalized auto-bench facts, `docs/optimization-patterns.md` documents

rule-backed and static patterns, and two bounded TLA models are checked with
`tla-ts` for per-case admission diversity and Q16 distinct-pair closure.

Q16 exports 18,314/24,623 dense brand/type/size groups carrying rank labels
and 118,250/236,900 distinct (group, supplier) probe pairs after the
bad-supplier anti-join.

The generic sorted-merge COUNT kernel counts pairs per group, and the
formatter orders by count descending then brand/type/size.

Raw part, supplier and partsupp Parquet mirrors remain the independent
standard SQL oracle.

The refreshed suite has 40 scenarios and 19 of 22 complete TPC-H queries
with zero unresolved, still bounded-specialized-suite and
`general_sota=false`.

The suite plan advances `next_action` to `extend_coverage(q21)` with 6
per-case patterns matched and 0 measured above-margin candidates.

### Exploration 1 (accepted): optimization rules are per-case patterns

- `optimization_patterns.py` defines six declarative rules keyed only on
  normalized facts such as `sorted_merge`, predicate count, build selectivity,
  join ratio, group density and carried columns. A match is a hypothesis or a
  regime audit; it never enters `above_margin_candidates` and never selects a
  global winner by query name.
- Static patterns whose semantics are not scalar workload facts (exact integer
  atom closure, PK/FK join elimination, composite join key, top-k formatter fold,
  anti-join row closure) remain documented in `docs/optimization-patterns.md`
  with their measured evidence.
- Auto-plan emits `optimization_patterns.catalog`, per-scenario matches,
  matched regimes and separate candidate hypotheses; the decision floor remains
  the measured 1% paired grid.

### Exploration 2 (accepted): diverse tla-ts models

- `docs/models/optimization-admission/` models sparse, dense and no-lever cases
  choosing different patterns or extending coverage; the global-winner mutation
  violates `PerCasePattern` and the unmeasured-promotion mutation violates
  `NoUnmeasuredPromotion`.
- `docs/models/q16-distinct/` models the Q16 part filter, bad-supplier
  anti-join, distinct-pair export and generic COUNT; pair-count, bad-supplier
  and dropped-filter mutations violate `DistinctExact` or `ExportedKeysValid`.
- Both models were checked with `/usr/local/bin/tla` (tla-ts 0.0.24, TLC2 rev
  `tla-ts`) and normalized results are stored beside each model.

### Exploration 3 (accepted): Q16 coverage closure

- Export ranks TPC-H brands and types lexicographically, filters parts to the
  Q16 brand/type/size domain, removes bad suppliers from partsupp, and emits
  dense groups plus distinct `(group, supplier)` pairs. Raw mirrors keep the
  standard Q16 SQL oracle independent.
- The generic kernel uses `AIGEN_AGG_COUNT` over pre-deduplicated pairs and
  carries brand/type/size ranks; the formatter sorts by count descending then
  labels and emits compact numeric tuples. SF1 and SF2 match standard DuckDB SQL
  exactly on all 18,314 and 24,623 rows.

## Architecture / Flow

```text
+-----------------------------------------------------------------+
| layer: normalized auto-bench facts                              |
| predicates, selectivity, join ratio, groups, carried columns    |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: declarative pattern catalog + tla-ts admission models    |
| per-case patterns; hypothesis != measured promotion             |
+-----------------------------------------------------------------+
                              |
                              v
+-----------------------------------------------------------------+
| layer: Q16 export closure + generic sorted-merge COUNT          |
| 18314/24623 groups; 118250/236900 distinct pairs; raw mirrors   |
+-----------------------------------------------------------------+
```

## Code and receipt targets

| Target                                                 | Change                                                       |
| ------------------------------------------------------ | ------------------------------------------------------------ |
| `scripts/optimization_patterns.py`                     | Six declarative per-case rules and suite summary             |
| `scripts/auto_plan.py` / `tests/test_auto_plan.py`     | Emit pattern matches without promotion; register compare_q16 |
| `docs/optimization-patterns.md`                        | Rule-backed and static optimization pattern reference        |
| `docs/models/optimization-admission/`                  | tla-ts per-case admission model, mutations and scope         |
| `docs/models/q16-distinct/`                            | tla-ts Q16 distinct closure model, mutations and scope       |
| `scripts/export_tpch.py`                               | Q16 dense groups, distinct probe pairs and raw mirrors       |
| `src/aigen_join_bench.c`                               | Q16 plan/formatter/dispatch and larger answer buffers        |
| `scripts/compare_q16.py` / `tests/test_compare_q16.py` | Standard Q16 SQL oracle, parser and exact answer hash guards |
| `docs/receipts/tpch-suite-q16-2026-12-22/`             | Refreshed 40-scenario suite, manifest and model plan         |
| `docs/receipts/parquet-q16-refresh-2026-12-22/`        | Refreshed Parquet read/write receipts at the same digest     |

## Verification gates

- Remote `verify`, `test`, `test-filc`, `test-lane`, `test-flow-tools`,
  `test-parquet-tools`, `test-suite-tools`; local `lint-docs`, `lint-public`,
  `code-lint` on changed source files and `mr-lint`.
- Changed-line coverage: 68/70 executable changed C lines (97.14%) in src/aigen_join_bench.c via gcov over the Q16 SF1 kernel pass plus the usage guard; Python guards pass.
- Q16 exact against standard DuckDB SQL at SF1/SF2; tla-ts positive and mutation
  configurations pass/fail at their named invariants; suite zero unresolved and
  source digest bound; Parquet receipts refreshed.

## Decision log

| Observation                                                 | Decision                                                                  |
| ----------------------------------------------------------- | ------------------------------------------------------------------------- |
| 0131 auto-plan found zero >1% candidates and pointed to q16 | Extend Q16 coverage while recording pattern and formal-model assets       |
| One global heuristic would erase per-case dynamic admission | Encode rules over facts, emit hypotheses separately, formalize diversity  |
| Q16 needs COUNT(DISTINCT) after an anti-join                | Pre-deduplicate group/supplier pairs and use generic COUNT with labels    |
| Q16 has 18k/24k rows, too large for repeated answer strings | Bind exact ordered tuple check with symmetric SHA-256 and compact samples |

## Results

Refreshed suite at digest
`083f8e13ba16d2b6ef1c3859ef5f95cbb201a8561045c9fc76e34c4c4e50c9f6`: 40
scenarios, zero unresolved, 19 complete queries, geometric-mean ratio

0.070142 (14.26x), 40 wins, worst 0.408001; auto-plan
next_action=`extend_coverage` (q21) with 38 scenarios carrying hardware
counters, 6 declarative pattern rules, 6 matched patterns, 1 candidate

hypotheses and 0 measured above-margin candidates.

Q16 suite receipts are 0.430/0.664 ms vs DuckDB 58.564/99.319 ms (ratios
0.007341/0.006687), groups 18314/24623, joined rows 118250/236900, exact
answer rows 18314/24623, answer SHA-256

`43bdd620f5b928025959fbfbc7c0396133fa9fc2e47c751f96f07f71dffcdf2d`/`1331facf947b2e906ad5f72c367954b3f900a252b956b7d86558db90cab083ab`;
all rows match the standard DuckDB Q16 SQL exactly.

Parquet read receipts are 28.426/56.741 ms (ratios 0.233210/0.254742); write
compare are 125.052/256.310 ms (ratios 0.279844/0.283616). `general_sota`
stays false.

## Remaining Unknowns

- The remaining three uncovered queries are capability gaps after Q16: Q21
  needs EXISTS/NOT EXISTS late-delivery presence and supplier output, Q20 needs
  a nested threshold with supplier attributes, and Q2 needs per-part argmin with
  deterministic supplier attributes. The catalog's next target is q21.
- Pattern rules only cover scalar receipt facts available in the current
  auto-bench schema; semantic patterns such as PK/FK elimination or exact atom
  export stay documented until a structured plan-feature field exists.
- tla-ts models are bounded decision/closure projections, not proofs of LLVM
  codegen, Parquet parsing, fairness or production-scale performance.
- Coverage remains bounded at 19 of 22 with `general_sota=false`; Q16 is
  single-thread and Q3 keeps its four-thread scenario.
