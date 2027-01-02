---
id: "0256"
title: "W97: software prefetch for two-string distinct group probes"
status: done
priority: P1
area: [group, cache, prefetch, fairness]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Prefetch next row hash slot before probing current row in two-string+two-int distinct group kernel; v41-only fair wall q16 -1.12%."
compat: "Only the four-key two-string+two-int distinct fast group path prefetches the next slot; output insertion order, hash collisions and semantics unchanged; v41 12/12 and local 22/22 outputs exact."
---

# W97: software prefetch for two-string distinct group probes

## Summary

- q16 group7 distinct inserts ~1.18M unique two-string+two-int keys into a hash table; each row probes a random slot in an 8+ MB slots array.
- W97 computes the next row hash one iteration ahead and issues a write-intent prefetch for its hash slot, overlapping L3 miss latency with current row probing.
- v41-only fair default single-thread 7 alternating rounds: q16 wall 368.3->364.2 ms (-1.12%), maxRSS 462.0->459.1 MB (-0.6%); other queries neutral; all v41 12/12 and local 22/22 outputs byte-identical.
- Changed instrumented executable C lines: 62/64 (96.9%); verification only on v41 because local environment is unstable.

## Geometry

```text
+------------------------------+
| two-string distinct group    |
+------------------------------+
               |
               v
+------------------------------+
| next hash slot prefetch      |
+------------------------------+
               |
               v
+------------------------------+
| hide L3 probe latency        |
+------------------------------+
```

## Evidence

| Check                 | Result                                 |
| --------------------- | -------------------------------------- |
| SF10 q16 wall         | 368.3 -> 364.2 ms (-1.12%)             |
| SF10 q16 maxRSS       | 462.0 -> 459.1 MB (-0.6%)              |
| Other queries         | neutral within noise                   |
| Exact outputs         | 12/12 v41 + 22/22 local byte-identical |
| Changed-line coverage | 62/64 (96.9%)                          |

## Decision log

| Observation                                  | Decision                                   |
| -------------------------------------------- | ------------------------------------------ |
| Random slot probe misses L3 per unique group | Compute next hash one row ahead            |
| Probe latency stalls pipeline                | Issue write-intent prefetch for next slot  |
| Output order must stay input order           | Keep insertion order and exact comparisons |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- Existing group fixtures cover fast distinct insertion and reference output equality.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-grouprefetch-2027-01-01/fair-ab.json.

## Boundaries and next

- Only fast distinct group with two string and two int keys uses one-row-ahead prefetch; all comparisons and output order unchanged.
- Next: extend prefetch/cache locality to group count and scan hot paths.
