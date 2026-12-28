---
id: "0191"
title: "W27: cross-side OR necessary-condition predicate pushdown across inner joins"
status: done
priority: P0
area: [fullchain, join-plan, predicate-pushdown, cache, advisor-model]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Factor OR-of-conjunction filters above inner joins into necessary per-side predicates and insert side filters before the join, shrinking intermediate rows and cache traffic without changing raw input or query semantics."
compat: "Plan normalization runs inside aigen_rel_finalize after normal validation and revalidates the rewritten DAG. Only inner-join filters whose DNF terms carry pure literals from both sides trigger the pass; mixed literals are ignored, terms lacking a side literal stop that side, DNF is capped at 8 terms and 8 literals per term, and filters are not pushed into scan nodes. Raw TSV bytes, fairness protocol, profile schema and query semantics are unchanged."
---

# W27: cross-side OR predicate pushdown

## Summary

- Added a generic plan-normalization pass in `src/aigen_rel.c` that detects
  filters above inner joins whose predicate is an OR of AND terms, derives
  necessary per-side predicates from each disjunct, clones the side predicate
  expressions with join-output columns remapped to the input schemas, inserts
  new FILTER nodes after each side source, and rewires the join inputs.
- The pass runs iteratively for newly inserted filters so a side predicate
  above another join can continue down to its build input. Insertion keeps
  the plan topological, shifts filter/project/join/group/topk inputs and root,
  reuses existing node schemas, and skips pushing into scan nodes to avoid
  extra scan kernel compilation.
- On TPC-H Q7 the final filter is `(supp_name=FRANCE AND cust_name=GERMANY)
  OR (supp_name=GERMANY AND cust_name=FRANCE)`. Necessary supplier/customer
  nation conditions now reduce the supplier build from 10k/20k to 798/1579
  rows and the customer build from 150k/300k to 12k/24k rows before joins,
  cutting the two expensive join outputs from 1.8M/3.65M rows to 145k/287k
  and then 11.7k/23.2k at SF1/SF2.
- Added `join_predicate_pushdown` to the advisor lever catalog and mapped the
  W27 feedback note to it so the model learns this plan/cache lever.

## Geometry

```text
+------------------------------------------------------+
| filter: (A=FR & B=DE) OR (A=DE & B=FR) on join(A,B)  |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| DNF terms -> pure-side necessary predicates          |
| left:  (A=FR OR A=DE)                                |
| right: (B=DE OR B=FR)                                |
+------------------------------------------------------+
                         |
                         v
+------------------------------------------------------+
| insert side filters before inner join; revalidate    |
| fewer intermediate rows, less cache/memory traffic   |
+------------------------------------------------------+
```

## Evidence

Alternating paired runs, core 31, 11 rounds per scale, exact oracle verified
on all timed runs; source-bound receipt under
`docs/receipts/sf1-q7-predicate-pushdown-2026-12-28/paired-ab.json`:

| Query | Implementation          | Old -> new        | Paired benefit |
| ----- | ----------------------- | ----------------- | -------------: |
| q7    | join predicate pushdown | 428.6 -> 352.9 ms | +20.28%        |
| q7    | join predicate pushdown | 975.8 -> 717.3 ms | +27.10%        |

- SF1 execute `+20.28%`, compile `-17.64%` (`31.1 -> 35.2 ms`, extra filter
  nodes), net elapsed `460.1 -> 385.7 ms` (`+16.18%`).
- SF2 execute `+27.10%`, compile `-19.12%` (`31.0 -> 37.7 ms`), net elapsed
  `1003.8 -> 756.2 ms` (`+24.67%`).
- Plan node count changes `14 -> 17`: supplier filter side, customer filter
  side, and the supplier filter pushed once more to its join input; scan
  nodes stay unfiltered so raw parsing is identical.
- Unit coverage in `tests/test_rel.c` checks exact pushdown results on a
  cross-side OR plan, AND folding per side, no-op single-side plans, DNF term
  and literal caps, no-side terms, and scan-source guards.

## Rejected during W27

- Relaxing dense direct join admission for probe-heavy builds regressed q7
  joins (`join9 +113 ms`, `join10 +163 ms`) and repeated W20's rejected
  probe-heavy direct domain experiment.
- Runtime AVX2 delimiter mask batching gave only small mixed changes and
  regressed filtered/lazy scans (q6/q12/q19); reverted to portable SSE2.
- Wider scan/predicate pushdown into scan nodes was skipped intentionally:
  extra scan filter compilation added compile cost without meaningful row
  reduction for the remaining small tables.

## Verification gates

- `make test` (including the new pushdown unit plans), `make test-lane`,
  `make test-filc`, `make lint-docs`, `python3 scripts/check-public-tree.py`
  and `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with the rewritten plan.
- `code-lint` 0 findings on changed files, `mr-lint` valid with changed-line
  coverage above 90%, `nmem-lint` valid, PR CI gates `gates` pass.

## Boundaries and next

- Trigger is shape-based, not query-name gated: only cross-side OR/AND
  filters above inner joins activate the pass; other queries and fixtures
  keep their original node graph and output.
- DNF/logic caps and scan guards keep compilation and memory changes bounded;
  non-triggering plans pay only a linear pre-scan.
- Next profile loop can add a `join_predicate_pushdown` profile fact/regime if
  more queries acquire filter-over-join shapes; current canonical SF1/SF2
  plans have Q7 as the only triggered scenario.
