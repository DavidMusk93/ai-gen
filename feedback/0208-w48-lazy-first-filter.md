---
id: "0208"
title: "W48: keep downstream chain filters lazy in fused scan filter decode"
status: done
priority: P0
area: [scan, lazy, filter, pipeline, cache]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Only columns consumed by the fused first filter stay eager in lane_scan_filter_execute; downstream chain filter columns decode after selection."
compat: "Fused first filter behavior, lazy column values, selection order, field validation and all query results are unchanged; later chain filters still run after selected-row decode."
---

# W48: keep downstream chain filters lazy in fused scan filter decode

## Summary

- `lane_scan_filter_execute` previously computed `lazy_mask` from every node
  in `filter_nodes`, even though only the first fused filter runs inside the
  scan loop; later chain filters execute after the selected output table is
  built in `lane_chain_fallback`.
- Passing `&filter_node, 1` keeps downstream-only columns lazy. q19 lineitem
  scan changes `lazy_columns` from 3 to 4: `l_quantity` is deferred and decoded
  only for the 214377 string-filter survivors instead of all 6001215 rows.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-lazy-first-filter-2026-12-29/paired-ab.json:
  q19 SF1 execute +8.28% total +8.74%; q19 SF2 execute +6.72% total +3.50%.
- All 44 SF1/SF2 raw mirrors exact with final binary
  ea57e97f12d16026464a5f84202f240e059f9bb726836eb17e7d7f49576e4bc6.
- Changed-line coverage is 1/1 executable changed C line (100.0%).

## Geometry

```text
+------------------------------------------------------+
| fused scan-filter old lazy mask                      |
| all chain filter columns eager before filter 2       |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| fused scan-filter new lazy mask                      |
| only filter 2 columns eager; filter 3 stays lazy     |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation    | Paired exec | Total elapsed |
| ----- | ----- | ----------------- | ----------: | ------------: |
| q19   | sf1   | first-filter lazy | +8.28%      | +8.74%        |
| q19   | sf2   | first-filter lazy | +6.72%      | +3.50%        |

- q19 SF1 execute median 251.9 -> 227.1 ms; q19 SF2 522.0 -> 497.9 ms.
- Profile shows lineitem scan lazy columns 3 -> 4 and lazy rows unchanged;
  only q19 changes lazy columns across the SF1 22-query profile suite.

## Decision log

| Observation                                                | Decision                                                                 |
| ---------------------------------------------------------- | ------------------------------------------------------------------------ |
| Only first filter runs inside fused scan-filter loop       | Pass single-element filter_node to lazy mask                             |
| Downstream chain filters run after selected table creation | Keep their columns lazy; selected rows decode before later filters       |
| Other queries keep same lazy mask                          | Passing filter_nodes[0] preserves existing eager columns for all of them |

## Verification gates

- make test, make test-filc, lint-docs, check-public-tree, git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 1/1 (100.0%) measured with gcov over test_rel_kernel.

## Boundaries and next

- Applies to fused scan-filter execution; lane_chain_execute keeps all chain
  filter columns eager because it applies every filter in one loop.
- Next: measure SF10 q19 and continue deferred decode work on runtime scans.
