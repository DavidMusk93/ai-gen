---
id: "0252"
title: "W93: streaming host multi-key join removes q20 JIT"
status: done
priority: P1
area: [join, host, jit, memory, fairness]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Host two fixed-width key inner joins with streaming chain hash build and probe, removing q20 JIT preparation while keeping lazy scan streaming; v41-only fair wall q20 -3.23% and maxRSS neutral."
compat: "Only inner joins with two I32/DATE column keys on non-filtered build sides and non-STR outputs use the host path; filtered builds keep prefilter/JIT behavior; v41 12/12 and local 22/22 outputs exact."
---

# W93: streaming host multi-key join removes q20 JIT

## Summary

- q20 join11 has two integer keys and remained JIT because host hash build/probe only supported single fixed-width keys.
- W93 adds a two-key host hash build/probe for inner joins, integrated into the streaming scan-filter-join chain so the lineitem scan remains fused and memory stays flat.
- v41-only fair default single-thread 7 alternating rounds: q20 wall 168.0 -> 162.6 ms (-3.23%), maxRSS 256.6 -> 256.5 MB neutral; other 11 queries neutral; all v41 12/12 and local 22/22 outputs byte-identical.
- Changed instrumented executable C lines: 200/216 (92.6%); verification only on v41 because local environment is unstable.

## Geometry

```text
+------------------------------+
| streaming multi-key join     |
+------------------------------+
               |
               v
+------------------------------+
| host 2-key hash build/probe  |
+------------------------------+
               |
               v
+------------------------------+
| no JIT join11 for q20        |
+------------------------------+
```

## Evidence

| Check                 | Result                                 |
| --------------------- | -------------------------------------- |
| SF1 q20 wall          | 168.0 -> 162.6 ms (-3.23%)             |
| SF1 q20 maxRSS        | 256.6 -> 256.5 MB neutral              |
| Other 11 queries      | neutral within noise                   |
| Exact outputs         | 12/12 v41 + 22/22 local byte-identical |
| Changed-line coverage | 200/216 (92.6%)                        |

## Decision log

| Observation                                      | Decision                                              |
| ------------------------------------------------ | ----------------------------------------------------- |
| q20 join11 has two I32 keys and JIT prep 8.5 ms  | Add two-key host hash build and probe                 |
| Disabling chain fusion increased scan RSS        | Integrate host hash probe into streaming chain join   |
| Filtered build side expects prefilter compaction | Keep filter build side on existing prefilter/JIT path |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- test_rel_kernel adds two-key join fixtures for streaming chain and normal host paths with duplicate matches.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-multijoin-2027-01-01/fair-ab.json.

## Boundaries and next

- Host path requires 2 inner fixed-width I32/DATE column keys, non-filtered build side and non-STR output columns; filtered build sides keep prefilter semantics.
- Next: q19 complex string filters fast path and further host string filter throughput.
