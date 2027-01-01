---
id: "0251"
title: "W92: SSE2 overlapping tail window for LIKE literal search"
status: done
priority: P1
area: [filter, string, like, cache, fairness]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Replace scalar LIKE literal tail search with an overlapping SSE2 window, cutting q13 comment filter time; v41-only fair wall q13 -1.98%."
compat: "Only unanchored LIKE segment searches with known slice start and at least 16 candidate bytes use the overlapping SSE2 tail; short slices and other callers keep the scalar tail; v41 12/12 and local 22/22 outputs exact."
---

# W92: SSE2 overlapping tail window for LIKE literal search

## Summary

- Host LIKE filters spend most time searching unanchored segments in short comment strings; after 16-byte SSE2 blocks the remaining <16 bytes were scanned scalar.
- W92 adds an overlapping 16-byte SSE2 tail window ending at `search_end`, masks earlier candidate bits, and checks matches in order; short slices keep the scalar fallback.
- v41-only fair default single-thread 7 alternating rounds: q13 wall 91.7 -> 89.9 ms (-1.98%); other 11 queries neutral; all v41 12/12 and local 22/22 outputs byte-identical.
- Changed instrumented executable C lines: 23/24 (95.8%); verification only on v41 because local environment is unstable.

## Geometry

```text
+------------------------------+
| LIKE pattern segment search  |
+------------------------------+
               |
               v
+------------------------------+
| SSE2 tail overlap window     |
+------------------------------+
               |
               v
+------------------------------+
| fewer scalar tail bytes      |
+------------------------------+
```

## Evidence

| Check                 | Result                                 |
| --------------------- | -------------------------------------- |
| SF1 q13 wall          | 91.7 -> 89.9 ms (-1.98%)               |
| Other 11 queries      | neutral within noise                   |
| Exact outputs         | 12/12 v41 + 22/22 local byte-identical |
| Changed-line coverage | 23/24 (95.8%)                          |

## Decision log

| Observation                                         | Decision                                          |
| --------------------------------------------------- | ------------------------------------------------- |
| Per-row LIKE comments end with <16 byte scalar tail | Add overlapping SSE2 tail window                  |
| Load must stay inside slice mapping                 | Require known slice start and >=16 candidate span |
| AVX2 and buffer callers have no slice start         | Keep original wrapper and scalar fallback         |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- test_rel adds long-tail LIKE match, miss, multi-candidate and wildcard cases.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-liketail-2027-01-01/fair-ab.json.

## Boundaries and next

- Tail optimization requires a known slice start and at least 16 candidate bytes; AVX2/buffer route calls keep the wrapper scalar tail.
- Next: optimize q19 string filters and q20 multi-key join build without regressing host locality.
