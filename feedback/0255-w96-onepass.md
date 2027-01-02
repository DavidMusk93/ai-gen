---
id: "0255"
title: "W96: single-pass sorted dense join run build"
status: done
priority: P1
area: [join, cache, memory, fairness]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Fuse sortedness check and run-table build for dense direct inner4 joins into one pass over the right key array; v41-only fair wall q16 -1.70%."
compat: "Only dense direct inner4 joins with unsorted fallback keep existing linked behavior; sorted run semantics and reverse duplicate output order unchanged; v41 12/12 and local 22/22 outputs exact."
---

# W96: single-pass sorted dense join run build

## Summary

- W94 checked right-key sortedness in a separate scan before building run tables, reading the 32 MB key array twice.
- W96 builds contiguous run tables while detecting sorted order in a single pass and falls back to linked build if a decrease appears.
- v41-only fair default single-thread 7 alternating rounds: q16 wall 376.2->369.9 ms (-1.70%), maxRSS 465.2->461.5 MB (-0.8%); other queries neutral; all v41 12/12 and local 22/22 outputs byte-identical.
- Changed instrumented executable C lines: 23/25 (92.0%); verification only on v41 because local environment is unstable.

## Geometry

```text
+------------------------------+
| sorted right key stream      |
+------------------------------+
               |
               v
+------------------------------+
| build runs while checking    |
+------------------------------+
               |
               v
+------------------------------+
| single pass over keys        |
+------------------------------+
```

## Evidence

| Check                 | Result                                 |
| --------------------- | -------------------------------------- |
| SF16 wall             | 376.2 -> 369.9 ms (-1.70%)             |
| SF16 maxRSS           | 465.2 -> 461.5 MB (-0.8%)              |
| Other queries         | neutral within noise                   |
| Exact outputs         | 12/12 v41 + 22/22 local byte-identical |
| Changed-line coverage | 23/25 (92.0%)                          |

## Decision log

| Observation                                          | Decision                                 |
| ---------------------------------------------------- | ---------------------------------------- |
| Sorted check and run build each scan right key array | Fuse detection and run construction      |
| Decrease mid-stream needs linked fallback            | Discard run arrays and build linked path |
| Duplicate output order must stay identical           | Keep descending run emission             |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- test_rel_kernel sorted/unsorted dense join fixtures pass exact reference digest.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-onepass-2027-01-01/fair-ab.json.

## Boundaries and next

- Only dense direct inner4 sorted right runs fuse detection/build; unsorted keys fall back to linked build.
- Next: further cache/bandwidth reductions in dense join and group hot loops.
