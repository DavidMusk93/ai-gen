---
id: "0204"
title: "W41: unpack packed raw slices once in flow string group-key bridge"
status: done
priority: P1
area: [flow, group, slice, packed, cache]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Unpack the 8-byte packed raw slice once per string group-key row in the flow bridge fast single-character path, avoiding repeated bitfield extraction on the q1 hot loop."
compat: "Flow bridge output codes, representative slices and string bytes are unchanged; only the hot single-character key branch reads the packed word once."
---

# W41: unpack packed raw slices once in flow string group-key bridge

## Summary

- W40 packed raw slice offsets/lengths into one 8-byte cell, but the flow
  group-key string bridge still repeatedly read bitfield fields on every row.
- The bridge now reads the packed word once and derives offset and length
  locally in the single-character fast path; multi-character branches and
  representative slices are unchanged.
- Paired A/B, core 31, 11 rounds, exact oracle every run; receipt under
  docs/receipts/sf1-flow-bridge-packed-slice-2026-12-29/paired-ab.json:
  q1 SF1 execute +6.39% (total +0.96%); q6 guard execute +3.65%, total +1.83%.
- Changed-line coverage is 4/4 executable changed C lines (100.0%).

## Geometry

```text
+------------------------------------------------------+
| old flow bridge hot loop                             |
| repeated bitfield offset/length extraction per row   |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new flow bridge hot loop                             |
| one packed load per row in single-char group path    |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation      | Paired exec | Total elapsed |
| ----- | ----- | ------------------- | ----------: | ------------: |
| q1    | sf1   | packed slice unpack | +6.39%      | +0.96%        |
| q6    | sf1   | guard               | +3.65%      | +1.83%        |

- All 44 SF1/SF2 mirrors pass exact oracle with final binary
  e019479a748277f2f44852681ac6eeb402d147cf4871fa7b3c889a872b092005.
- q1 hot flow group key bridge preserves output codes and strings.

## Decision log

| Observation                                                           | Decision                                                      |
| --------------------------------------------------------------------- | ------------------------------------------------------------- |
| W40 bitfield extraction repeated in flow bridge hot loop              | Unpack packed 8-byte slice once in single-character fast path |
| Multi-character branch not on q1 hot path                             | Keep original branches unchanged to minimize risk and diff    |
| q1 paired execute improves 6.39% while total +0.96% due compile noise | Record both honestly                                          |

## Verification gates

- make test, make test-lane, make test-filc, Python tests, lint-docs,
  check-public-tree, git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 4/4 (100.0%).

## Boundaries and next

- Only the single-character fast path changes; multi-character string map
  behavior, sorting/order and output slicing are unchanged.
- Next: recover remaining packed-slice hot-path overhead and continue SF100
  heavy-query execution optimization.
