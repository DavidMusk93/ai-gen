---
id: "0247"
title: "W87: compact-lazy single-active-DATE raw tile scanner"
status: done
priority: P1
area: [raw, scan, compact-lazy, cache, fairness]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Add a dedicated compact-lazy raw tile scanner for plans with exactly one eager DATE column, removing per-delimiter generic field dispatch; fair default single-thread q15 wall -5.13%, q14 wall -4.17%, q20 wall -3.93%, q7 wall -3.11%, other eight v41 queries neutral."
compat: "Only compact-lazy plans with one active DATE field and all other fields skipped take the dedicated path; multi-active and all-string layouts keep W83/W78 scanners and other compact layouts keep the generic scan; all 22 local SF1 and 12 v41 outputs match W86 byte for byte."
---

# W87: compact-lazy single-active-DATE raw tile scanner

## Summary

- W86 fair profiles show compact-lazy generic scanning still dominates four
  v41 SF1 queries: q7 115 ms, q14 101 ms, q15 94 ms, q20 95 ms (28-54% of
  each query's execute time). Every row paid generic field-type dispatch and
  raw_store_field handling for skipped fields though only one DATE value is
  materialized and row_offsets record the row boundary.
- W87 routes compact-lazy layouts with exactly one eager field and that field
  being DATE to a dedicated tile scanner. It keeps the SSE2 delimiter-mask
  chunk loop, validates skipped tabs/newline ordering, parses the active date
  directly into the typed target, and stores row offsets for lazy decode.
- Fair v41 default single-thread (7 alternating rounds, taskset core 10,
  wall and wait4 total CPU) on 12 queries: q15 138.2 -> 131.1 ms (-5.13%),
  q14 150.6 -> 144.3 ms (-4.17%), q20 175.7 -> 168.7 ms (-3.93%), q7
  284.9 -> 276.8 ms (-3.11%); the other eight queries stay neutral within
  noise, and total process CPU tracks wall.
- All 22 local SF1 outputs and 12 v41 outputs match W86 byte for byte.
  Changed instrumented executable C lines: 152/152 (100.0%); coverage build
  disables the target-clone/hot attributes so gcov instruments the scanner.
- Rejected experiments kept out of the final code: widening the LIKE buffer
  scan to 2048-row tiles regressed q13 +22.8% because individual fragments
  are common; pdep skip runs and a per-chunk 64-byte fast path were slower
  on v41 (no BMI2 and most rows cross chunk boundaries).

## Geometry

```text
+------------------------------+
| compact-lazy raw tile        |
+------------------------------+
               |
               v
+------------------------------+
| one active DATE field        |
+------------------------------+
               |
               v
+------------------------------+
| direct date store + offsets  |
+------------------------------+
```

## Evidence

| Check                 | Result                                     |
| --------------------- | ------------------------------------------ |
| SF1 q15 wall          | 138.2 -> 131.1 ms (-5.13%)                 |
| SF1 q14 wall          | 150.6 -> 144.3 ms (-4.17%)                 |
| SF1 q20 wall          | 175.7 -> 168.7 ms (-3.93%)                 |
| SF1 q7 wall           | 284.9 -> 276.8 ms (-3.11%)                 |
| Other eight queries   | neutral within noise                       |
| Total process CPU     | tracks wall on all gains                   |
| Exact outputs         | 22/22 local SF1 + 12/12 v41 byte-identical |
| Changed-line coverage | 152/152 (100.0%)                           |

## Decision log

| Observation                            | Decision                                   |
| -------------------------------------- | ------------------------------------------ |
| Four lazy queries have one eager DATE  | Dedicated single-date compact tile scanner |
| Generic scan dispatches skipped fields | Direct typed active date store + offsets   |
| Slices remain contiguous across rows   | Keep SSE2 64/16-byte delimiter chunk masks |
| v41 has no BMI2 and rows cross chunks  | Reject pdep and per-chunk fast path        |
| Individual LIKE fragments are common   | Reject wide LIKE buffer route (q13 +22.8%) |
| Multiversion clone helps hot scanners  | Keep target_clones; measure coverage in O0 |

## Verification gates

- Local and v41 make test passed; v41 make test-lane passed.
- Added test_raw fixtures for active DATE in middle and last positions,
  CRLF stripping, EOF partial row, short/wrong delimiter rows, invalid date,
  and exact tile-boundary EOF.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipts under docs/receipts/sf1-singledate-2027-01-01/fair-ab.json.

## Boundaries and next

- The dedicated path requires compact_lazy, row_offsets, field_count >= 2,
  exactly one active field, and that field type DATE. Multi-active layouts
  (W83 mixed scanner or generic) and all-string layouts (W78 compact string
  slices) keep their existing paths; file-level errors preserve wrong field
  count vs date parse messages.
- Next: compact-lazy multi-active scanners for q12/q19-shaped layouts and
  all-active I32/I32/STR scans such as q13 orders.
