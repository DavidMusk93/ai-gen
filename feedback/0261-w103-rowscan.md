---
id: "0261"
title: "W103: fixed-shape raw row scans, paired compact decode, and hoisted host string conjunctions"
status: done
priority: P1
area: [raw, scan, decode, host, cache, fairness]
created: 2027-01-02
updated: 2027-01-02
target_gain: "Add table-validated fixed-shape row scanning for eager decimal layouts, paired compact lazy row decoding, a compact skip/date/string layout scanner, and hoisted string pack conjunction loops; v41-only fair wall q1 -6.75%, q7 -2.64%, q19 -2.05%, q12 -1.07%, q21 -1.07%, q14 -0.73%."
compat: "Fixed-shape row paths validate canonical field widths and fall back to the exact scalar row parser for CRLF, unusual widths, signed/wide or malformed values and near-EOF rows; compact paired decoders fall back to raw_decode_value on any non-canonical field, extra fields keep the existing error paths, and v41 12/12 outputs are byte-identical."
---

# W103: fixed-shape raw row scans, paired compact decode, and hoisted host string conjunctions

## Summary

- W102 profiles showed raw scanners still at 30-73% of query cycles, lazy compact decode at 15-22% of q7/q20, and host string pack filtering at 11-17% of q19.
- W103 adds a width-table validated fixed-shape fast row parser for the eager date/string/string/decimal layout (q1): canonical widths share paired SSE2 decimal conversion while unusual rows use an out-of-line exact row fallback.
- Compact lazy row decoding now pairs adjacent I32/I32 and DEC2/DEC2 targets in the four-field leading layout, and handles an I32/I32 prefix with one skipped active field followed by a DEC2 (q7/q20); scalar and signed inputs fall back to the existing decoder.
- A dedicated compact skip/date/string tile scanner replaces the generic loop for three-field skip/date/string projections (q12 orders), with a mid-stream activation reset and exact fallback.
- Host string conjunction filtering hoists masks and lengths for one/two short literals and single long literals, using branchless masked-word comparisons.
- v41-only fair default single-thread 7 alternating rounds: q1 260.99->243.38 ms (-6.75%), q7 254.44->247.73 ms (-2.64%), q19 199.63->195.54 ms (-2.05%), q12 271.39->268.49 ms (-1.07%), q21 266.18->263.32 ms (-1.07%), q14 130.35->129.40 ms (-0.73%), SF10 q16 330.04->328.98 ms (-0.32%); other queries neutral within +/-1.0%; maxRSS neutral; v41 12/12 outputs byte-identical.
- Changed instrumented executable lines: 658/699 (94.1%; remaining lines are defensive malformed-input/near-EOF branches); verification only on v41 because local environment is unstable.

## Geometry

```text
+----------------------------------+
| aligned chunk newline masks      |
+----------------------------------+
                 |
                 v
+----------------------------------+
| width-table shape validation     |
+----------------------------------+
                 |
                 v
+----------------------------------+
| paired fast or exact fallback    |
+----------------------------------+
                 |
                 v
+----------------------------------+
| paired compact lazy decode       |
| hoisted host string conjunction  |
+----------------------------------+
```

## Evidence

| Check                 | Result                           |
| --------------------- | -------------------------------- |
| SF1 q1 wall           | 260.99 -> 243.38 ms (-6.75%)     |
| SF1 q7 wall           | 254.44 -> 247.73 ms (-2.64%)     |
| SF1 q19 wall          | 199.63 -> 195.54 ms (-2.05%)     |
| SF1 q12 wall          | 271.39 -> 268.49 ms (-1.07%)     |
| SF1 q21 wall          | 266.18 -> 263.32 ms (-1.07%)     |
| SF1 q14 wall          | 130.35 -> 129.40 ms (-0.73%)     |
| SF10 q16 wall         | 330.04 -> 328.98 ms (-0.32%)     |
| Other five queries    | neutral within +/-1.0% noise     |
| MaxRSS                | neutral within noise             |
| Exact outputs         | v41 12/12 byte-identical vs W102 |
| Changed-line coverage | 658/699 (94.1%)                  |

## Decision log

| Observation                                           | Decision                                                      |
| ----------------------------------------------------- | ------------------------------------------------------------- |
| q1 eager scanner paid per-delimiter dispatch          | Width-table row fast path with out-of-line exact fallback     |
| q7/q20 lazy decode called per selected row            | Pair adjacent I32/I32 and DEC2/DEC2 SSE2 conversions          |
| q12 orders used generic compact loop                  | Add dedicated compact skip/date/string scanner                |
| q19 host string pack re-read pack per row             | Hoist masks/lengths for 1-2 short and 1 long literal          |
| Row-wise q12/q15/q21 rewrites and 2-row date batching | Rejected: fewer instructions but lower IPC, +3-9% wall        |
| Compact tail-slices scanner and 2-int group shortcut  | Rejected: q19 +8.2%, q21/q22 +1.3-1.7%, q16 neutral           |
| Bitwise branchless host pack compare                  | Required: short-circuit logical operators regressed q19 +9.2% |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- tests/test_raw.c adds canonical-width, CRLF, EOF, malformed, extra-field, paired-decode, near-EOF and compact skip/date/string fixtures; tests/test_rel_kernel.c adds short/long string conjunction fixtures.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-rowscan-2027-01-02/fair-ab.json.

## Boundaries and next

- Fixed-shape fast row parsing applies only to validated canonical field widths within mapped safe bounds; all other rows use the exact scalar row parser and report the existing field/column errors.
- Paired compact decode applies to leading four-field I32/I32/DEC2/DEC2 and I32/I32/skip/DEC2 targets; duplicate, reordered, signed, wide or malformed targets use the existing decoder.
- Next: extend compact row fast paths to remaining generic mixed layouts and reduce host join/group probe latency on remaining q16/q21 heavy nodes.
