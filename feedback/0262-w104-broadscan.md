---
id: "0262"
title: "W104: date pair lookup parsing, chunked row newlines, host group prefetch, and dense LIKE compaction"
status: done
priority: P1
area: [raw, scan, host, group, like, cache, fairness]
created: 2027-01-02
updated: 2027-01-02
target_gain: "Add a two-byte ASCII date-pair lookup, make paired date parsing reuse it, switch q1 fixed-shape rows to persistent 64-byte line masks, prefetch host two-string group keys, and compact LIKE buffer-route selections by 64-bit words; v41 7-round fair wall q6 -8.31%, q12 -7.07%, q14 -5.92%, q1 -5.90%, q22 -4.44%, q7 -4.21%, q20 -3.82%, q15 -3.34%, q16 -2.80%, q21 -2.55%, q13 -0.80%."
compat: "The date lookup rejects non-digit pairs through a 0xFF sentinel and keeps exact month/day/year validation, 1900..2100 civil table and days_from_civil fallback; paired date parsing calls the same exact parser. The chunked q1 row scanner keeps the existing canonical-width shape checks and exact slow row parser for CRLF, wide, malformed and short rows. Group prefetch and LIKE word compaction preserve row order and fall back to existing scalar paths; v41 12/12 outputs are byte-identical."
---

# W104: date pair lookup parsing, chunked row newlines, host group prefetch, and dense LIKE compaction

## Summary

- W103 v41 profiles showed date parsing and scanner bodies still at 50-73% of query cycles across q1/q6/q7/q12/q14/q15/q20/q21/q22, host two-string group hashing at 26% of q16 with string-load stalls, and LIKE output compaction at 8% of q13.
- Raw date parsing now uses a two-byte ASCII digit lookup table with a 0xFF sentinel, decoding year/month/day in one table pass while preserving exact validation and civil-day conversion; paired date parsing reuses the same parser instead of a separate SSE2 pair path.
- The fixed-shape date/string/string/DEC4 row scanner now obtains row ends from persistent 64-byte newline masks (carry across tiles and chunks) instead of a per-row newline scan; canonical-width shapes and the exact slow row parser remain unchanged.
- The host two-string group fast path prefetches upcoming string keys three rows ahead and uses L1 slot prefetch, hiding string-load and random-slot stalls on high-cardinality groups.
- The LIKE buffer route compacts selected rows by 64-bit words, using vector-friendly dense full-word stores and ctz iteration for sparse or tail words.
- v41-only fair default single-thread 7 alternating rounds: q6 153.07->140.35 ms (-8.31%), q12 269.90->250.82 (-7.07%), q14 130.18->122.47 (-5.92%), q1 245.12->230.66 (-5.90%), q22 38.94->37.21 (-4.44%), q7 249.43->238.94 (-4.21%), q20 157.38->151.37 (-3.82%), q15 119.83->115.83 (-3.34%), SF10 q16 332.15->322.84 (-2.80%), q21 265.37->258.59 (-2.55%), q13 90.75->90.02 (-0.80%); q19 197.55->198.24 (+0.35%) within noise; maxRSS neutral; v41 12/12 outputs byte-identical.
- Changed instrumented executable lines: 97/98 (99.0%; remaining line is a defensive offset clamp); verification only on v41 because local environment is unstable.

## Geometry

```text
+----------------------------------+
| two-byte digit lookup date parse |
+----------------------------------+
                 |
                 v
+----------------------------------+
| paired dates + chunk line masks  |
+----------------------------------+
                 |
                 v
+----------------------------------+
| group prefetch + LIKE compactor  |
+----------------------------------+
```

## Evidence

| Check                 | Result                           |
| --------------------- | -------------------------------- |
| SF1 q6 wall           | 153.07 -> 140.35 ms (-8.31%)     |
| SF1 q12 wall          | 269.90 -> 250.82 ms (-7.07%)     |
| SF1 q14 wall          | 130.18 -> 122.47 ms (-5.92%)     |
| SF1 q1 wall           | 245.12 -> 230.66 ms (-5.90%)     |
| SF1 q22 wall          | 38.94 -> 37.21 ms (-4.44%)       |
| SF1 q7 wall           | 249.43 -> 238.94 ms (-4.21%)     |
| SF1 q20 wall          | 157.38 -> 151.37 ms (-3.82%)     |
| SF1 q15 wall          | 119.83 -> 115.83 ms (-3.34%)     |
| SF10 q16 wall         | 332.15 -> 322.84 ms (-2.80%)     |
| SF1 q21 wall          | 265.37 -> 258.59 ms (-2.55%)     |
| SF1 q13 wall          | 90.75 -> 90.02 ms (-0.80%)       |
| SF1 q19 wall          | 197.55 -> 198.24 ms (+0.35%)     |
| MaxRSS                | neutral within noise             |
| Exact outputs         | v41 12/12 byte-identical vs W103 |
| Changed-line coverage | 97/98 (99.0%)                    |

## Decision log

| Observation                                         | Decision                                                      |
| --------------------------------------------------- | ------------------------------------------------------------- |
| Date parsing still 10-19% of cycles in nine queries | Two-byte ASCII pair LUT with exact validation; 4.25 ns/call   |
| Paired dates paid a separate SSE2 conversion path   | Reuse two LUT date calls; pair 11.5 -> 7.8 ns microbenchmark  |
| q1 paid per-row newline scans across 6M rows        | Persistent 64-byte line masks with mid-tile state carry       |
| q16 group spent 26% stalled on string loads/slots   | Row+3 string prefetch and L1 slot prefetch; node7 65.3->57 ms |
| q13 LIKE buffer route copied rows one at a time     | 64-bit word dense stores and ctz sparse/tail compaction       |
| Rowwise eager I32/I32 and skip/I32/STR rewrites     | Rejected: q16 +2%, q7 +1.3%, q13 +12.5% wall                  |
| MAP_POPULATE and scanner block prefetch             | Rejected: mixed +3-4% or q19 +27.5%; keep lazy mappings       |
| AVX-512 LIKE scan and active-field loop restructure | Rejected: neutral q13, +1.7-2.6% q15/q20                      |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- tests/test_raw.c adds malformed non-digit date pairs, 1900/2101 table boundaries, non-digit fast-shape dates and a long chunk-spanning row; tests/test_rel.c adds sparse, dense full-word, negated and tail-word LIKE buffer-route compaction fixtures.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-broadscan-2027-01-02/fair-ab.json.

## Boundaries and next

- The date LUT table is 64 KiB initialized once per process to the 0xFF sentinel; non-digit pairs, invalid month/day and years outside 1900..2100 keep exact rejection or days_from_civil semantics.
- The chunked q1 scanner applies to validated canonical widths; CRLF, wide, malformed and short rows fall back to the exact scalar row parser and keep existing errors.
- Next: extend 64-byte mask scanning to remaining eager layouts without rowwise IPC regressions, and reduce host filter and join probe latency on q13/q19/q21 heavy nodes.
