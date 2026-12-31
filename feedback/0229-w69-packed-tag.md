---
id: "0229"
title: "W69: packed 8-bit tag and 24-bit group id in group7 slots"
status: done
priority: P1
area: [lane, group, hash, cache]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Pack the W66 byte tag into the top 8 bits of the existing uint32 group slot value when rows fit 24-bit group ids, eliminating the separate tag array allocation and extra cacheline read per probe."
compat: "For rows <= 0xFFFFFE, slots store (tag<<24)|(group_id+1); exact key comparison still runs on tag match. Larger row counts fall back to generic group path instead of aliasing 24-bit ids."
---

# W69: packed 8-bit tag and 24-bit group id in group7 slots

## Summary

- W66 added a separate byte tag array (2MB at SF10) on top of the 8MB slot
  table; every probe collision read slot array plus tag array, an extra cache
  stream/allocation.
- W69 packs tag (8 bits) and group_id+1 (24 bits) into the existing uint32
  slot when rows <= 0xFFFFFE: one slot load gives both tag and group id;
  exact value/string comparison stays on tag match. Larger row counts return
  to the generic path rather than risking truncated group ids.
- Measured on ssh v41 (128-core host, taskset -c 10, 11 alternating rounds):
  SF10 q16 node7 75.61 -> 68.76 ms (-9.06%), total CPU 399.4 -> 395.9 ms
  (+0.88%); SF1 node7 5.37 -> 5.11 ms, total CPU 47.7 -> 47.9 ms (neutral).
- Final binary SHA-256:
  060653dc6b417d6f08cb48206152d8ab618d10f8c98a3396a460d5abdc592364.
- Changed executable C lines covered 6/6 (100%) by group fixtures.

## Geometry

```text
+---------------------------+
| hash probe slot uint32    |
+---------------------------+
              |
              v
+---------------------------+
| tag8 + group24 in one load|
+---------------------------+
              |
              v
+---------------------------+
| exact key compare on tag  |
+---------------------------+
```

## Evidence

| Check                  | Result                     |
| ---------------------- | -------------------------- |
| v41 SF10 q16 node7     | 75.61 -> 68.76 ms (-9.06%) |
| v41 SF10 q16 total CPU | 399.4 -> 395.9 ms (+0.88%) |
| v41 SF1 q16 node7      | 5.37 -> 5.11 ms (-4.8%)    |
| v41 SF1 q16 total CPU  | 47.7 -> 47.9 ms (neutral)  |
| Changed-line coverage  | 6/6 (100.0%)               |

## Decision log

| Observation                                       | Decision                                          |
| ------------------------------------------------- | ------------------------------------------------- |
| Separate tag array adds 2MB and second probe read | Pack tag into slot high 8 bits                    |
| 24-bit group id limit                             | Gate rows<=0xFFFFFE; larger rows use generic path |
| Exactness requires same key => same hash/tag      | Keep full key comparison on tag match             |

## Verification gates

- Executed ssh v41 `make test` passed and `make test-filc` passed with
  filc-sdk; local make test and make test-filc passed.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed C line coverage 6/6 (100%) via gcov.

## Boundaries and next

- Only four-key two-string distinct group fast path and rows<=0xFFFFFE;
  slot high bits now encode tag; output group order and keys unchanged.
- Next: q16 group8 cache layout or raw scan hotspots separately.
