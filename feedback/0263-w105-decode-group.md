---
id: "0263"
title: "W105: lazy decode prefetch, 32-byte delimiter extraction, and host group string-hash reuse"
status: done
priority: P1
area: [decode, raw, host, group, cache, fairness]
created: 2027-01-02
updated: 2027-01-02
target_gain: "Add distance-2 row prefetch to three compact lazy decoders, extract the first four field delimiters from two 16-byte masks in the leading-field decoders, and reuse string hashes in the host two-string group and count fast paths; v41 7-round fair wall q16 -2.31%, q7 -1.95%, q20 -1.22%, others neutral within noise."
compat: "Prefetch changes are hints only. The 32-byte delimiter path activates only for four delimiters with no early newline and otherwise falls through unchanged to the exact 16-byte/scalar delimiter loop and its errors; decoded values and errors are unchanged. Host group string hashes are reused only when packed slice offset and length match the previous key, otherwise hashes are recomputed; v41 12/12 outputs are byte-identical."
---

# W105: lazy decode prefetch, 32-byte delimiter extraction, and host group string-hash reuse

## Summary

- W104 v41 profiles showed lazy compact decoding at 20-32% of q7/q14/q15/q20 with selected row-offset and string loads, leading-field delimiter scanning consuming per-row loops in compact decoders, and q16 group hashing still dominated by repeated string hash work and string-load stalls.
- Three compact-lazy multi-target decoders now prefetch the row start two selected rows ahead, hiding row-offset and lazy-row memory latency without changing iteration order; dense and sparse selections both validate the lookahead row.
- The leading I32/I32/DEC2/DEC2 and I32/I32/skip/DEC2 decoders now extract four field ends from a 32-byte pair of delimiter masks and ctz when four delimiters are present and the first three are tabs; short rows, long rows, and malformed newline positions fall back to the existing exact 16-byte/scalar loop.
- The host two-string group fast path caches each string hash keyed by packed slice identity and reuses it when consecutive rows share the same slice; the count fast path reuses cached string hashes for unchanged slices as well.
- v41-only fair default single-thread 7 alternating rounds: SF10 q16 322.09->314.64 ms (-2.31%), q7 241.27->236.57 (-1.95%), q20 154.50->152.61 (-1.22%), q22 37.82->37.56 (-0.69%), q13 90.95->90.58 (-0.41%); q1/q6/q12/q14/q15/q19/q21 neutral within noise; maxRSS neutral; v41 12/12 outputs byte-identical.
- Changed instrumented executable lines: 93/93 (100.0%); verification only on v41 because the local environment is unstable.

## Geometry

```text
+----------------------------------+
| distance-2 lazy row prefetch     |
+----------------------------------+
                 |
                 v
+----------------------------------+
| 32-byte first-4 delimiter scan   |
+----------------------------------+
                 |
                 v
+----------------------------------+
| host group string-hash reuse     |
+----------------------------------+
```

## Evidence

| Check                 | Result                           |
| --------------------- | -------------------------------- |
| SF10 q16 wall         | 322.09 -> 314.64 ms (-2.31%)     |
| SF1 q7 wall           | 241.27 -> 236.57 ms (-1.95%)     |
| SF1 q20 wall          | 154.50 -> 152.61 ms (-1.22%)     |
| SF1 q22 wall          | 37.82 -> 37.56 ms (-0.69%)       |
| SF1 q13 wall          | 90.95 -> 90.58 ms (-0.41%)       |
| SF1 q14 wall          | 122.23 -> 122.02 ms (-0.17%)     |
| SF1 q19 wall          | 198.18 -> 197.87 ms (-0.16%)     |
| SF1 q21 wall          | 259.53 -> 259.16 ms (-0.14%)     |
| SF1 q15 wall          | 114.39 -> 114.25 ms (-0.11%)     |
| SF1 q1 wall           | 232.72 -> 232.28 ms (-0.19%)     |
| SF1 q6 wall           | 141.74 -> 141.79 ms (+0.04%)     |
| SF1 q12 wall          | 249.33 -> 249.81 ms (+0.19%)     |
| MaxRSS                | neutral within noise             |
| Exact outputs         | v41 12/12 byte-identical vs W104 |
| Changed-line coverage | 93/93 (100.0%)                   |

## Decision log

| Observation                                         | Decision                                                        |
| --------------------------------------------------- | --------------------------------------------------------------- |
| Lazy decode stalled on row-offset and row payload   | Prefetch selected row+2 in three decoders; q7 -1.5%, q20 -2.3%  |
| Leading-field delimiters scanned 16 bytes at a time | Two 16-byte masks + ctz for first four fields; q7/q20 -0.7-1.2% |
| q16 group recomputed identical string hashes        | Reuse hash by packed slice identity; q16 -2.62% node7 pass      |
| q16 count path still recomputed repeated hashes     | Reuse cached string hashes for unchanged slices; q16 -0.3-0.6%  |
| Non-temporal row_offsets stores                     | Rejected: q14 +16.1%, q7 +7.3% wall                             |
| Host AVX2 range/compare and LIKE anchor skip        | Rejected: neutral or slight regressions                         |
| Simplified group hash mix and count prefetch        | Rejected: neutral within noise                                  |
| Pair-unrolled eager and scanner block prefetch      | Rejected: neutral q16, q19 block prefetch +27.5%                |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- tests/test_raw.c adds three-row dense prefetch fixtures for the pair and skip decoders plus a long-row fallback fixture for the 32-byte delimiter path; existing lane fixtures cover the string-hash reuse paths.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-broadscan-2027-01-02/fair-ab-w105.json.

## Boundaries and next

- Prefetch distance is a hint only and never changes which rows are decoded or output ordering.
- The fast delimiter path requires at least 32 bytes remaining, four delimiter bits in the first 32 bytes and no newline among the first three; all other rows keep the exact fallback decoder and errors.
- Host string-hash reuse only applies when packed slice offset and length match the previous row; otherwise and on all probe mismatches the existing exact comparisons remain.
- Next: push raw date/string predicates into lazy compact scanners, reduce q19 compact_slices branch cost and q13/q21 join/probe latency without rowwise IPC regressions.
