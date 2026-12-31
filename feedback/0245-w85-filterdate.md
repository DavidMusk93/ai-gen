---
id: "0245"
title: "W85: dedicated filtered raw tile scanner for date/decimal layouts"
status: done
priority: P1
area: [raw, filter, tile, pipeline, fairness]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Add a row-oriented filtered raw tile scanner for exact all-active [DATE,DEC2,DEC2,DEC2] layouts with static numeric field checks; fair default single-thread q6 wall -7.11%."
compat: "Only exact layout plus static kind 0/1/3 checks dispatch; runtime filters, row filters, unsupported checks, skipped fields and other schemas keep the generic path; CRLF, EOF, field-count error and malformed value semantics stay identical."
---

# W85: dedicated filtered raw tile scanner for date/decimal layouts

## Summary

- W84 profile showed q6 filtered raw scan consumes 141 ms of 143 ms execute
  over 184 MB and 6 M rows.
- W85 adds raw_tile_filtered_layout_kind and the row-oriented
  raw_tile_next_filtered_date_dec3 scanner. It tracks tab and newline masks
  separately, rejects date-failing rows with one newline popcount, validates
  the four-field shape per row, writes kept slices directly and keeps the
  generic path for runtime filters and unsupported layouts.
- Fair v41 default single-thread (7 alternating rounds, taskset core 10,
  wall and wait4 total CPU): SF1 q6 wall 170.3 -> 158.2 ms (-7.11%);
  q1/q13/q16/q19/q21/q22 neutral within noise; total CPU tracks wall; maxRSS
  neutral. All 22 local SF1 outputs and 7 v41 outputs match byte for byte.
- Changed instrumented executable C lines: 17/17 (100.0%) from raw tests and
  local query runs.

## Geometry

```text
+------------------------------+
| filtered tile next           |
+------------------------------+
               |
               v
+------------------------------+
| exact static date+dec3 gate  |
+------------------------------+
               |
               v
+------------------------------+
| newline-mask row fast path   |
+------------------------------+
```

## Evidence

| Check                 | Result                                   |
| --------------------- | ---------------------------------------- |
| SF1 q6 wall           | 170.3 -> 158.2 ms (-7.11%)               |
| SF1 q1/q13            | 273.4 -> 272.3 / 91.3 -> 90.9 ms neutral |
| SF1 q19/q21/q22       | -1.21% / +0.11% / +0.76% noise-neutral   |
| SF10 q16 wall         | 383.1 -> 382.4 ms (-0.18%)               |
| Total process CPU     | 170.2 -> 158.1 ms on q6, tracks wall     |
| maxRSS                | 245.2 -> 245.3 MB on q6, neutral         |
| Exact outputs         | 22/22 local SF1 + 7/7 v41 byte-identical |
| Changed-line coverage | 17/17 (100.0%)                           |

## Decision log

| Observation                                | Decision                              |
| ------------------------------------------ | ------------------------------------- |
| q6 filtered raw scan is 141/143 ms execute | Dispatch exact filtered layout        |
| Date range rejects ~98% of rows early      | Row-mask scan + newline popcount skip |
| Static checks only cover 0/1/3 field kinds | Gate exact layout and kind/type       |
| Runtime, row, skip and malformed cases     | Keep generic filtered scanner         |

## Verification gates

- Local and v41 make test / make test-filc passed; all outputs exact.
- Added filtered date layout fixtures for CRLF, invalid dates/decimals,
  long decimal fallback, EOF no-newline, field-count errors and gate
  fallbacks including midstream filter setup.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipts under docs/receipts/sf1-filterdate-2026-12-31/fair-ab.json.

## Boundaries and next

- Only exact all-active [DATE,DEC2,DEC2,DEC2] with static kind 0/1/3 checks
  dispatch; runtime filters, row filters, skipped fields and other layouts
  stay on the generic path.
- Next: evaluate compact-lazy multi-column string layouts and other high
  volume filtered scans under fair default single-thread.
