---
id: "0205"
title: "W42: SWAR fixed-width fast path for runtime-filter I32 key parsing"
status: done
priority: P0
area: [raw, runtime_filter, scan, swar, pipeline]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Parse runtime join-key I32 decimals up to 8 digits with one 8-byte SWAR load, validate digit bytes in parallel, and unpack the packed runtime slice once per row; keep malformed or longer keys on the existing scalar parser."
compat: "Runtime filter bitmap membership semantics, key range checks, fallback parsing and all query answers are unchanged; only the fast decimal I32 path changes."
---

# W42: SWAR fixed-width fast path for runtime-filter I32 key parsing

## Summary

- q17's runtime join-key bitmap scan parsed l_partkey with a serial digit loop
  for every lineitem row and read the packed runtime slice bitfields per row.
- raw_runtime_i32 now loads up to 8 digits at once, masks and validates the
  ASCII bytes in parallel, aligns the digits and computes the value with a
  fixed-weight multiply-add; invalid or longer keys fall back to scalar parse.
- The runtime branch also unpacks the packed 8-byte slice once per row.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-runtime-swar-i32-2026-12-29/paired-ab.json:
  q17 SF1 paired execute +21.98%, total +23.60%; q6 exec +0.79%, total +3.23%;
  q1 exec -3.33% noisy, total +2.99%.
- All 44 SF1/SF2 raw mirrors pass exact oracle with final binary
  ee43ca8872191e85a3b92db6aa3867734a1c59c3840e708a48c74b59ceaeafba.
- Changed-line coverage is 22/23 executable changed C lines (95.65%).

## Geometry

```text
+------------------------------------------------------+
| old runtime key parse                                |
| per-row slice bitfields + serial digit multiply loop |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new runtime key parse                                |
| one 8-byte load, SWAR digit validation, tree sum     |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation   | Paired exec | Total elapsed |
| ----- | ----- | ---------------- | ----------: | ------------: |
| q1    | sf1   | guard            | -3.33%      | +2.99%        |
| q6    | sf1   | guard            | +0.79%      | +3.23%        |
| q17   | sf1   | SWAR runtime I32 | +21.98%     | +23.60%       |

- Exact oracle verified every timed run and all 44 SF1/SF2 mirrors.
- Coverage uncovered line is the malformed or longer key scalar fallback return.

## Decision log

| Observation                                                | Decision                                                            |
| ---------------------------------------------------------- | ------------------------------------------------------------------- |
| q17 scan parses decimal partkey with serial loop every row | Use one 8-byte load + SWAR digit validation for keys up to 8 digits |
| Runtime branch reads packed slice bitfields per row        | Unpack packed slice once in runtime branch                          |
| Malformed or 9+ digit keys need exact fallback             | Keep scalar parse fallback path unchanged                           |
| q1 guard total positive while execute noisy                | Record mixed guard numbers honestly                                 |

## Verification gates

- make test, make test-lane, make test-filc, lint-docs, check-public-tree,
  git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 22/23 (95.65%).

## Boundaries and next

- Fast path accepts 1 to 8 ASCII decimal digits; empty, malformed, negative or
  9+ digit keys use the existing scalar parser.
- Next: SF2/SF100 q17 runtime scan scaling and further packed-slice hot-path cleanup.
