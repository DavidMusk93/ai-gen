---
id: "0210"
title: "W50: reuse SSE eight-digit conversion in runtime-filter I32 key parsing"
status: done
priority: P0
area: [raw, runtime_filter, scan, simd, pipeline]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Replace the runtime I32 SWAR weighted-sum loop with the existing SSE eight-digit conversion helper after left-aligning 1..8 digit keys."
compat: "Runtime key parsing semantics are unchanged: malformed, signed and wider keys fall back to the exact scalar parser; kept/rejected decisions and all query answers stay exact."
---

# W50: reuse SSE eight-digit conversion in runtime-filter I32 key parsing

## Summary

- `raw_runtime_i32` previously validated 1..8 digit keys with SWAR and
  evaluated the value as eight separate multiply-add terms on every runtime
  row.
- W50 left-aligns the key bytes with `raw_digit_pad[length]` and reuses
  `raw_convert_digits8`, which validates and converts all eight digit bytes
  with SSE2 `pmaddwd` stages; malformed, signed, empty and wider keys still
  call the exact scalar parser.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-runtime-sse-i32-2026-12-30/paired-ab.json:
  q17 SF1 execute +16.16% total +9.90%, SF2 execute +13.82% total +13.19%;
  q9 SF2 execute +4.05% total +8.92%; q3 SF1 +6.30%/+7.61%; q4 SF1 execute
  +5.29%; q18 SF1 +3.28%/+0.55% (q18 SF2 and q8 SF1 mixed within shared-host
  noise; no-oracle CPU minima were neutral/positive).
- All 44 SF1/SF2 raw mirrors exact with final binary
  6587ace401e941d312373a50827854eaf39dbbe68c8fc62af5443111416b967c.
- Changed-line coverage is 4/4 executable changed C lines (100.0%).

## Geometry

```text
+------------------------------------------------------+
| old runtime I32 key path                             |
| SWAR validate then eight multiply-add terms          |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new runtime I32 key path                             |
| align key bytes then SSE eight-digit conversion      |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation  | Paired exec | Total elapsed |
| ----- | ----- | --------------- | ----------: | ------------: |
| q3    | sf1   | SSE runtime I32 | +6.30%      | +7.61%        |
| q4    | sf1   | SSE runtime I32 | +5.29%      | +0.46%        |
| q9    | sf2   | SSE runtime I32 | +4.05%      | +8.92%        |
| q17   | sf1   | SSE runtime I32 | +16.16%     | +9.90%        |
| q17   | sf2   | SSE runtime I32 | +13.82%     | +13.19%       |
| q18   | sf1   | SSE runtime I32 | +3.28%      | +0.55%        |

- q17 SF1 execute median 84.8 -> 75.2 ms; q17 SF2 160.2 -> 139.8 ms;
  q9 SF2 598.1 -> 542.9 ms.
- Microbenchmark over q17 lineitem runtime keys: SWAR weighted sum 36.6 ms
  versus SSE conversion 23.7 ms.
- Shared-host guard runs on q8/q18 varied by several percent; a no-oracle CPU
  minimum check showed neutral to positive changes for q18 SF2 and q8 SF1.

## Decision log

| Observation                                                | Decision                                                              |
| ---------------------------------------------------------- | --------------------------------------------------------------------- |
| Runtime I32 keys are 1..8 ASCII digits in runtime scans    | Reuse raw_convert_digits8 after left-aligning bytes                   |
| SWAR weighted sum does eight multiply-adds per row         | Replace conversion with SSE pmaddwd stages already used by raw parser |
| Signed, malformed, empty and wider keys need exact grammar | Keep aigen_raw_parse_scalar fallback on conversion failure            |
| Code layout can shift unrelated scan timings               | Validate with 11-round paired exact oracle and CPU minimum guards     |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, check-public-tree,
  git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 4/4 (100.0%) measured with gcov over test_raw.

## Boundaries and next

- Applies only to runtime-filter I32 key parsing with 1..8 digit fields;
  other widths and malformed inputs retain the exact scalar parser.
- Synthetic runtime fixture covers valid, negative fallback, rejected and
  CR-trimmed last-field keys.
- Next: validate runtime SSE conversion on SF10 and inspect remaining delimiter
  loop overhead in runtime-filtered scans.
