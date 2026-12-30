---
id: "0217"
title: "W57: specialized two-string two-int distinct group path"
status: done
priority: P1
area: [lane, group, hash, pipeline, cache]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Add a typed distinct-group fast path for four keys (two string slices followed by two 32-bit numeric/date columns with no aggregates), avoiding per-row key/aggregate stack arrays and generic leaf loops while preserving first-seen group order and cache-friendly linear probing."
compat: "Group output rows, key slices, first-seen order, duplicate detection, hash-table continuation and output capacity checks stay exact; other group shapes keep the generic host kernel."
---

# W57: specialized two-string two-int distinct group path

## Summary

- q16 dedup group node7 has four keys (brand string, type string, size
  i32, supplier i32) and no aggregates; the generic host group kernel built
  per-row stack arrays, ran nested key/aggregate loops and hashed every string
  through the generic byte hash.
- W57 adds a typed distinct-group loop for this shape: direct slice and int
  loads, compact first/last-word string hashing, splitmix finalization, linear
  probing with integer prechecks before string equality, and direct output
  writes. First-seen group order and exact duplicate semantics stay unchanged.
- Official paired exact-oracle q16 results: SF1 execute +9.36% (total +1.60%),
  SF2 execute +21.01% (total +14.41%). Controlled no-oracle CPU medians:
  SF1 +4.55%, SF2 +17.18%.
- SF10 q16 exact oracle drops from 728.8 ms to 575.8 ms (-21.0%).
  SF100 q16 no-oracle execute CPU drops from 13.42 s to 11.04 s (-17.7%),
  both keeping answer_rows 27840.
- Final binary SHA-256:
  a545a2b45644a8b6ebedd6029d0bfaca0561be9834e4fa256eea470aef36daee.
- Changed-line coverage is 100/100 executable changed C lines (100.0%)
  measured with gcov over test_rel_kernel; q16 fixture covers creation,
  duplicate probing and exact reference agreement.

## Geometry

```text
old generic distinct group
  per row: key arrays -> nested key/agg loops -> byte hash -> probe -> create
new 2str2int distinct path
  per row: direct 2 slices + 2 int32 -> first/last hash -> mixed slot
           -> int equality precheck -> slice equality -> direct output write
```

## Evidence

| Check                   | Result                                 |
| ----------------------- | -------------------------------------- |
| q16 paired SF1 execute  | +9.36% (total +1.60%)                  |
| q16 paired SF2 execute  | +21.01% (total +14.41%)                |
| q16 SF10 exact oracle   | 728.8 -> 575.8 ms (-21.0%), 27840 rows |
| q16 SF100 no-oracle CPU | 13.42 -> 11.04 s (-17.7%), 27840 rows  |
| Changed C line coverage | 100/100 (100.0%) over test_rel_kernel  |

- Plan-shape audit across q1..q22: only q16 node7 matches the key shape
  (STR, STR, I32/DATE, I32/DATE) with no aggregates.
- Existing q16 exact fixture verifies both lane modes against the reference.

## Decision log

| Observation                                                         | Decision                                                                                       |
| ------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| q16 group7 dominates SF1/SF2 group time and scales heavily at SF100 | Specialize typed 2-string + 2-int distinct shape                                               |
| Generic loop rebuilt key/agg descriptor arrays every row            | Hoist direct slice/int pointers and write output directly                                      |
| Full byte hash costs multiple multiplies per string                 | Use length + first/last words + splitmix finalization; integer precheck avoids string compares |
| First-seen group order affects reference digest                     | Append new groups sequentially as generic path does                                            |
| Group8 count shape was slightly slower in prototype                 | Keep group8 on generic path; dispatch only distinct group7 shape                               |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, lint-public,
  git diff --check, code-lint, mr-lint and nmem-lint.
- q16 exact oracle SF1/SF2/SF10; SF100 answer_rows matches 27840.
- Changed C line coverage 100/100 (100.0%) measured with gcov.

## Boundaries and next

- Fast path requires non-sorted fallback, four keys, no aggregates and
  STR/STR/32-bit/32-bit key types; all other group shapes keep the generic
  host kernel.
- Next: consider a typed 2-string + 1-int COUNT path for q16 group8 only if
  benchmarks show a stable gain, or optimize other high-scale multi-key group
  shapes.
