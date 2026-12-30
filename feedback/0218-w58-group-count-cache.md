---
id: "0218"
title: "W58: cached key-copy lookup for two-string count group"
status: done
priority: P1
area: [lane, group, hash, cache, pipeline]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Add a typed two-string plus 32-bit key COUNT group path with a direct-mapped hash cache and compact key-copy table, avoiding random probes in the oversized main hash table and random source-string reads for repeated keys."
compat: "Group rows, first-seen output order, duplicate counts, existing-table continuation, long-string fallback and capacity checks stay exact; unsupported shapes keep the generic host kernel."
---

# W58: cached key-copy lookup for two-string count group

## Summary

- q16 node8 counts suppliers per (brand string, type string, size i32).
  With 1.18M SF10 rows but only 27,840 groups, the generic group kernel
  probes an 8 MB 2M-bucket table and re-reads source strings on every row,
  making group8 almost as expensive as group7.
- W58 adds a typed two-string + 32-bit key COUNT path with a direct-mapped
  hash cache and a compact per-group key-copy table. Cache hits verify
  length/value/inline key bytes from hot memory, increment the count and skip
  main-table probing; misses fall back to the existing main hash table and
  update the cache. Long strings or cache-disabled continuation rows use the
  exact main path.
- SF10 group8 profile drops from 137.95 ms to 80.15 ms (-41.9%). Controlled
  no-oracle SF10 CPU median improves 640.4 -> 557.8 ms (+12.90%, min +9.07%);
  SF10 exact oracle execute drops 613.95 -> 496.67 ms (-19.1%).
- Official paired q16 exact oracle: SF1 execute +5.62% total +2.92%, SF2
  execute -2.18% total +1.42% (SF2 execute medians 97.55 -> 96.08 ms).
  SF100 q16 no-oracle CPU 11.04 -> 10.62 s (-3.9%), answer_rows 27840.
- Final binary SHA-256:
  6b5755073d3b4d8d6b6c22bdb504321f8a8c1283bced0866a023a6f10ed0c43c.
- Changed-line coverage is 138/138 executable changed C lines (100.0%)
  measured with gcov over test_rel_kernel; added group_count_cache_fixture
  covers cache hits, key copies, long-string fallback and growth past 1024
  groups.

## Geometry

```text
old count group
  row -> hash strings -> random probe 8MB table -> random source key read
new cached count group
  row -> hash strings -> direct cache entry + key copy -> count += 1
                              -> miss: main table probe + refresh cache
```

## Evidence

| Check                    | Result                                   |
| ------------------------ | ---------------------------------------- |
| q16 SF10 group8 profile  | 137.95 -> 80.15 ms (-41.9%)              |
| q16 SF10 CPU median      | 640.4 -> 557.8 ms (+12.90%)              |
| q16 SF10 CPU minimum     | 603.7 -> 548.9 ms (+9.07%)               |
| q16 SF10 exact oracle    | 613.95 -> 496.67 ms (-19.1%), 27840 rows |
| q16 paired SF1/SF2 total | +2.92% / +1.42%                          |
| q16 SF100 no-oracle CPU  | 11.04 -> 10.62 s (-3.9%), 27840 rows     |
| Changed C line coverage  | 138/138 (100.0%) over test_rel_kernel    |

## Decision log

| Observation                                           | Decision                                                                                       |
| ----------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| 27.8K groups probe a 2M-bucket table every row        | Add direct-mapped cache of group keys/ids                                                      |
| Re-reading source key slices hits large mmap randomly | Copy short keys into compact per-group table and verify against inline bytes                   |
| Small-scale cache must not add allocation pressure    | Size cache and key storage from input row count; disable cache when continuing existing groups |
| Long strings do not fit compact key copies            | Fall back to exact main-table probe without caching                                            |
| Earlier full-size cache regressed SF1/SF2             | Adaptive cache sizing restored neutral SF1/SF2 while preserving SF10/SF100 gains               |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, lint-public,
  git diff --check, code-lint, mr-lint and nmem-lint.
- q16 exact oracle SF1/SF2/SF10; SF100 answer_rows 27840.
- Changed C line coverage 138/138 (100.0%) measured with gcov.

## Boundaries and next

- Fast path requires non-sorted fallback, three keys (STR, STR, 32-bit),
  COUNT aggregate and a non-empty row batch; all other shapes use the generic
  host kernel.
- Next: evaluate compact key copies for other duplicate-heavy multi-key
  groups, or cache group7 hash-chain metadata if cache pressure permits.
