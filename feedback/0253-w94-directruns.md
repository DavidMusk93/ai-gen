---
id: "0253"
title: "W94: contiguous run table for sorted dense-domain join"
status: done
priority: P1
area: [join, cache, memory, fairness]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Represent sorted right keys of dense-domain inner4 joins as contiguous run start/count tables instead of a per-row linked next array; v41-only fair wall q16 -2.54%."
compat: "Only dense-domain inner joins matching the four-column STR STR I32 I32 direct-inner4 shape with a sorted right key table avoid the linked next array; unsorted and other join shapes keep existing linked/chain behavior; v41 12/12 and local 22/22 outputs exact."
---

# W94: contiguous run table for sorted dense-domain join

## Summary

- q16 join6 builds a dense-domain table over 7.99M sorted partsupp keys and allocated a 32 MB per-row linked next array.
- W94 detects a sorted right key column for the direct-inner4 shape and stores only per-key contiguous run start/count arrays, probing each run in the same descending duplicate order as the linked path.
- v41-only fair default single-thread 7 alternating rounds: q16 wall 382.9 -> 373.2 ms (-2.54%), maxRSS 460.0 -> 461.5 MB within noise; other queries neutral; all v41 12/12 and local 22/22 outputs byte-identical.
- Changed instrumented executable C lines: 92/98 (93.9%); verification only on v41 because local environment is unstable.

## Geometry

```text
+------------------------------+
| sorted dense join build      |
+------------------------------+
               |
               v
+------------------------------+
| contiguous run start/count   |
+------------------------------+
               |
               v
+------------------------------+
| no per-row linked next       |
+------------------------------+
```

## Evidence

| Check                 | Result                                 |
| --------------------- | -------------------------------------- |
| SF16 wall             | 382.9 -> 373.2 ms (-2.54%)             |
| SF16 maxRSS           | 460.0 -> 461.5 MB within noise         |
| Other queries         | neutral within noise                   |
| Exact outputs         | 12/12 v41 + 22/22 local byte-identical |
| Changed-line coverage | 92/98 (93.9%)                          |

## Decision log

| Observation                                       | Decision                                 |
| ------------------------------------------------- | ---------------------------------------- |
| Sorted right keys form contiguous runs            | Store run start and count per dense slot |
| Linked path emits duplicates in reverse row order | Emit runs in descending row order        |
| Unsorted or other shapes need linked chain        | Keep existing linked next fallback       |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- test_rel_kernel adds sorted and unsorted dense join fixtures with duplicate keys and reference digest comparison.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-directruns-2027-01-01/fair-ab.json.

## Boundaries and next

- Only dense-domain inner4 joins with sorted I32/DATE right key avoid linked next; unsorted keys and other shapes keep existing behavior.
- Next: further reduce cache/bandwidth costs in dense join and raw scan hot loops.
