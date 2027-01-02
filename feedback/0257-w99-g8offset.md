---
id: "0257"
title: "W99: slice-offset last-group fast path for two-string count groups"
status: done
priority: P1
area: [group, cache, join, fairness]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Detect consecutive identical slice offsets/lengths and int value in two-string+int count group, skipping hash and cache probe; v41-only fair wall q16 -4.28%."
compat: "Fast path only applies when both string slices have identical raw offsets and lengths plus equal int value; all other rows use existing hash/cache/probe path unchanged; v41 12/12 outputs exact."
---

# W99: slice-offset last-group fast path for two-string count groups

## Summary

- q16 group8 counts two strings plus an int; join output reuses the same left string slices across supplier matches, creating consecutive identical slice offsets/lengths and size values.
- W99 detects this identity cheaply with register comparisons and increments the last group count directly, skipping string hashing and cache/slot probe; all other rows keep existing hash/cache path.
- v41-only fair default single-thread 7 alternating rounds: q16 wall 364.6->349.0 ms (-4.28%), maxRSS 464.6->463.6 MB; other queries neutral; v41 12/12 outputs byte-identical.
- Changed instrumented executable C lines: 21/21 (100.0%); verification only on v41 because local environment is unstable.

## Geometry

```text
+------------------------------+
| repeated slice offsets       |
+------------------------------+
               |
               v
+------------------------------+
| fast last-group hit          |
+------------------------------+
               |
               v
+------------------------------+
| skip hash and cache          |
+------------------------------+
```

## Evidence

| Check                 | Result                     |
| --------------------- | -------------------------- |
| SF10 q16 wall         | 364.6 -> 349.0 ms (-4.28%) |
| SF10 q16 maxRSS       | 464.6 -> 463.6 MB          |
| Other queries         | neutral within noise       |
| Exact outputs         | v41 12/12 byte-identical   |
| Changed-line coverage | 21/21 (100.0%)             |

## Decision log

| Observation                                          | Decision                              |
| ---------------------------------------------------- | ------------------------------------- |
| Consecutive rows share exact slice offsets and value | Fast-increment last group             |
| Exact offsets/lengths prove equal bytes              | Avoid hash and byte compare safely    |
| Non-identical slices may still equal text            | Fall back to existing hash/cache path |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- test_rel_kernel adds count-group fixture with repeated identical slices (join reuse) and distinct offsets same text, covering fast hit and cache-hit update paths.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-g8offset-2027-01-01/fair-ab.json.

## Boundaries and next

- Fast path requires identical slice offsets/lengths and int value; other rows keep hash/cache behavior; group output order unchanged.
- Next: look for similar repeated-slice identity patterns in other group kernels and joins.
