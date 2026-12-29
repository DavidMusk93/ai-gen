---
id: "0201"
title: "W37: filter lineitem by F orders before both groups"
status: done
priority: P0
area: [fullchain, plan, join, group, sorted-merge, cache, memory]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Join the 729k-row filtered F-order key stream into the sorted lineitem scan before q21 late and min/max groups, halving group input rows and reusing the sorted merge join."
compat: "Query answer, oracle, schemas and join/group semantics stay unchanged; q21 node count 18/root17 preserved and the existing sorted merge kernel handles the sorted left scan and sorted F-order build."
---

# W37: filter lineitem by F orders before both groups

## Summary

- q21 previously grouped all 6M lineitem rows in two separate groups (late
  count/min/max and order min/max), then joined orders status F later.
- Joining the filtered F-order stream (729k sorted unique orderkeys) into
  lineitem before both groups halves both group inputs (1.82M late, 2.90M
  order rows) and uses sorted chain inner merge, removing the later F-order
  join.
- Alternating paired runs, core 31, 11 rounds, exact oracle every timed run;
  receipt under
  `docs/receipts/sf1-q21-early-f-order-filter-2026-12-29/paired-ab.json`:
  q21 SF1 sorted merge join 283.1 -> 268.7 ms (paired +2.18%, total +4.73%);
  q21 SF2 sorted merge join 579.5 -> 539.4 ms (paired +6.08%, total +6.72%).

## Geometry

```text
+------------------------------------------------------+
| old q21                                              |
| lineitem scan 6M -> late filter/group + order group  |
| orders F filter 729k joined later                    |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new q21                                              |
| orders F 729k + lineitem 6M -> sorted merge join     |
| 2.90M rows -> late group 1.82M + order group 2.90M   |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation                  | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | ------------------------------- | ----------------- | ------------------: | ------------: |
| q21   | sf1   | early F-order join + merge copy | 276.8 -> 264.2 ms | +6.31%              | +4.06%        |
| q21   | sf2   | early F-order join + merge copy | 585.5 -> 570.2 ms | +5.32%              | +2.63%        |

- Profile pass, core 31: candidate join node 7 is `join_sorted_merge=1`,
  producing 2,901,744 rows; late group input drops to 1,828,911 and order
  group input to 2,901,744 (from 3,793,296 and 6,001,215); later F-order join
  is removed.
- Exact oracle verified on all 44 timed runs and all 44 TPC-H raw mirrors.

## Decision log

| Observation                                                             | Decision                                                    |
| ----------------------------------------------------------------------- | ----------------------------------------------------------- |
| Both q21 groups processed all lineitem rows before matching F orders    | Join filtered F order keys into lineitem before both groups |
| Orders F keys are sorted unique and lineitem scan is sorted by orderkey | Reuse chain sorted inner merge join instead of hash probing |
| Matched projection is four left int32 columns with no right payload     | Add specialized four-int32 copy path in host merge apply    |
| Later join with F orders becomes redundant after early semi filter      | Remove later join and remap supplier join keys directly     |

## Rejected during W37

- Semi join before groups: chain semi join used hash probing and took 193 ms;
  inner sorted merge with left-only mapping is equivalent because order keys
  are unique and much faster.
- Runtime-only filtered raw scan slim path: gcov/microbench showed under 1%
  scan gain and complexity/risk without paired support; reverted.
- LIKE anchor prefix scoring: q13 SF2 paired -3.54%, inconsistent; reverted.
- Single-predicate-column raw admission: q14 regressed about 59%; reverted.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, Python tests,
  `make lint-docs`, `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors exact oracle with candidate binary
  `d21dc4a8ccf42ca96e8d2fa3e24fe9ed5d3acd96d78045aa2f5580fe30bbe5ae`.
- Changed C line coverage measured with gcov over `test_rel` q21 plan test.
- `code-lint`, `mr-lint` and `nmem-lint` pass on changed files and PR body.

## Boundaries and next

- q21 keeps 18 nodes and root 17; both groups, supplier joins, wait group and
  topn expressions stay equivalent.
- Next targets: scan delimiter/parse kernel and filtered-scan memory traffic.
