---
id: "0260"
title: "W102: paired vector raw scans and row-wise compact last-date scanner"
status: done
priority: P1
area: [raw, scan, sse2, cache, fairness]
created: 2027-01-02
updated: 2027-01-02
target_gain: "Pair adjacent decimal/I32/date fields into shared SSE2 multiply-add conversions and scan compact last-date tiles row-wise; v41-only fair wall q1 -4.91%, q14 -3.58%, q7 -3.56%, q21 -3.18%, q16 -2.35%."
compat: "Only specialized raw scanner interiors change; signed, wide, malformed or near-EOF values fall back to the exact existing scalar parsers, non-last compact single-date layouts keep the existing delimiter scanner, and v41 12/12 outputs are byte-identical."
---

# W102: paired vector raw scans and row-wise compact last-date scanner

## Summary

- W101 profiles showed raw type decoding and delimiter loops at 40-70% of query cycles across the twelve v41 queries.
- W102 adds shared SSE2 paired conversions for adjacent DECIMAL(15,2), I32 and DATE fields in the specialized date/string/decimal, eager I32_I32 and I32_I32_DATE_DATE scanners; the paired paths validate sixteen digits at once and share the three multiply-add stages before falling back to the existing exact scalar parsers on signed, wide or malformed fields.
- The compact single-active-DATE scanner now handles active-last layouts row-wise: it classifies tab/newline masks once per 64-byte block, validates the tab count per row, locates the fixed trailing date field and emits row offsets without a per-delimiter field dispatch loop.
- v41-only fair default single-thread 7 alternating rounds: q1 273.42->259.99 ms (-4.91%), q14 133.98->129.19 ms (-3.58%), q7 263.57->254.18 ms (-3.56%), q21 275.25->266.51 ms (-3.18%), SF10 q16 338.88->330.92 ms (-2.35%); other queries neutral within +/-0.4%; maxRSS neutral; v41 12/12 outputs byte-identical.
- Changed instrumented executable C lines: 436/437 (99.8%); verification only on v41 because local environment is unstable.

## Geometry

```text
+----------------------------------+
| delimiter / tile scanner         |
+----------------------------------+
                 |
                 v
+----------------------------------+
| prepare two digit words          |
| shared SSE2 validation           |
| shared 3-stage madd              |
+----------------------------------+
                 |
                 v
+----------------------------------+
| scalar exact fallback            |
| on signed/wide/malformed         |
+----------------------------------+
```

## Evidence

| Check                 | Result                           |
| --------------------- | -------------------------------- |
| SF1 q1 wall           | 273.42 -> 259.99 ms (-4.91%)     |
| SF1 q14 wall          | 133.98 -> 129.19 ms (-3.58%)     |
| SF1 q7 wall           | 263.57 -> 254.18 ms (-3.56%)     |
| SF1 q21 wall          | 275.25 -> 266.51 ms (-3.18%)     |
| SF10 q16 wall         | 338.88 -> 330.92 ms (-2.35%)     |
| SF1 q19 wall          | 201.01 -> 199.53 ms (-0.74%)     |
| Other seven queries   | neutral within +/-0.4% noise     |
| MaxRSS                | neutral within noise             |
| Exact outputs         | v41 12/12 byte-identical vs W101 |
| Changed-line coverage | 436/437 (99.8%)                  |

## Decision log

| Observation                                | Decision                                                 |
| ------------------------------------------ | -------------------------------------------------------- |
| Adjacent decimal/I32 pairs dominated loops | Pair 8-byte aligned digit words into shared SSE2 stages  |
| Eager I32_I32 and tile I32/date scanners   | Reuse paired conversion with exact scalar fallback       |
| Compact last-date scanner paid per field   | Use row-wise newline/tab masks and fixed trailing date   |
| Early fixed-prefix branch in q1 scanner    | Rejected: q1 +7.6% due to added per-delimiter branch     |
| SWAR scalar digit conversion               | Rejected: q1 +14.7% vs SSE2 conversion                   |
| Row-wise q12 and active-middle scanners    | Rejected: q12 +2.0%, q15/q20 +2.5-8.4%                   |
| MAP_POPULATE and 4096-row tile variants    | Rejected: mixed or large (q1 +46.8% at 4096) regressions |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- tests/test_raw.c adds edge fixtures for long rows, exact tile boundaries, no-newline tails, signed/wide decimals, invalid dates/numbers, CR handling and malformed field counts.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-rawscan-2027-01-02/fair-ab.json.

## Boundaries and next

- Paired fast paths require positive digit-only fields within mapped zero-page safe bounds; any other value or near-EOF field uses the exact existing scalar parser.
- Row-wise compact single-date scanning applies only when the single active DATE is the last field; active-middle, compact ship-date and filtered scanners keep their existing paths.
- Next: extend row-wise layout techniques to other compact mixed layouts and reduce remaining lazy compact decode costs on q7/q20.