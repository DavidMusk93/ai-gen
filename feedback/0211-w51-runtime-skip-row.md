---
id: "0211"
title: "W51: finish rejected runtime scan rows in a tight cross-chunk delimiter loop"
status: done
priority: P0
area: [raw, runtime_filter, scan, pipeline, cache]
created: 2026-12-30
updated: 2026-12-30
target_gain: "After runtime key precheck rejects in a tab field, finish the row's remaining fields and newline in a dedicated delimiter loop that refills 64-byte chunks directly instead of returning to the generic filtered loop for each field."
compat: "Tab/newline validation, field-count errors, total_rows counting, early_reject reset and near-EOF tail fallback stay exact; kept rows keep the original slice storage and final filter path."
---

# W51: finish rejected runtime scan rows in a tight cross-chunk delimiter loop

## Summary

- W49 skipped the rejected runtime key slice; W51 skips the generic
  per-field filtered loop overhead for the remaining fields of that rejected
  row.
- When the runtime precheck rejects in a tab field, a tight inner loop
  consumes remaining delimiters from the current mask, refills the next 64-byte
  chunk directly while fields remain, validates each tab/newline, finishes the
  row with `FILTER_FINISH_ROW`, and leaves leftover mask bits for following
  rows. Near EOF it falls back to the normal loop for the tail.
- Normal non-runtime and kept-row paths stay unchanged; near-EOF rejected rows
  still use the normal validation path.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-runtime-row-skip-2026-12-30/paired-ab.json:
  q17 SF1 execute +6.11% total +6.52%, SF2 execute +9.04% total +3.92%;
  q9 SF1 execute +3.86% total +2.58%, SF2 execute +8.10% total +21.12%;
  q5 SF1 execute -1.57% total +1.31%; q18 SF1 -4.39% total -2.55%; q3 SF1
  execute +1.95%; q4 SF1 execute -0.08% total +1.79%.
- No-oracle CPU medians: q17 +6.35%, q9 +2.17%, q5 +2.54%, q4 +4.67%;
  q18 CPU minimum +1.6% and q3 minimum neutral, indicating guard paired noise.
- All 44 SF1/SF2 raw mirrors exact with final binary
  cbf0f35061b0afaa8c8722466bff0094d077ac9aebdbdffb95a691169ae51331.
- Changed-line coverage is 30/32 executable changed C lines (93.75%).

## Geometry

```text
+------------------------------------------------------+
| old rejected runtime row path                        |
| per-field generic loop returns for each delimiter    |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new rejected runtime row path                        |
| tight loop finishes row and refills 64-byte chunks   |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation    | Paired exec | Total elapsed |
| ----- | ----- | ----------------- | ----------: | ------------: |
| q3    | sf1   | rejected row skip | +1.95%      | -0.12%        |
| q4    | sf1   | rejected row skip | -0.08%      | +1.79%        |
| q5    | sf1   | rejected row skip | -1.57%      | +1.31%        |
| q9    | sf1   | rejected row skip | +3.86%      | +2.58%        |
| q9    | sf2   | rejected row skip | +8.10%      | +21.12%       |
| q17   | sf1   | rejected row skip | +6.11%      | +6.52%        |
| q17   | sf2   | rejected row skip | +9.04%      | +3.92%        |
| q18   | sf1   | rejected row skip | -4.39%      | -2.55%        |

- q17 SF1 execute median 117.2 -> 108.5 ms; q9 SF2 786.4 -> 617.4 ms.
- CPU medians confirmed q17 +6.35%, q9 +2.17%, q5 +2.54% and q4 +4.67%;
  q18/q3 guard paired swings were not confirmed by CPU minimum checks.
- A 160-byte runtime row fixture covers chunk refill inside the tight loop and
  the following kept row.

## Decision log

| Observation                                                  | Decision                                                                 |
| ------------------------------------------------------------ | ------------------------------------------------------------------------ |
| Rejected rows previously re-entered generic loop per field   | Consume remaining delimiters in a dedicated inner loop                   |
| Rejected rows can cross 64-byte scan chunk boundaries        | Refill the next 64-byte chunk directly inside the tight loop             |
| Near-EOF tails use tail mask handling outside 64-byte chunks | Break to normal loop with next_field state for exact EOF behavior        |
| Tab/newline and field count errors must remain exact         | Validate every delimiter and goto filtered_field_count_error on mismatch |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, check-public-tree,
  git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 30/32 (93.75%) measured with gcov over test_raw;
  the two uncovered lines are delimiter-mismatch error gotos.

## Boundaries and next

- Applies only when runtime precheck rejects in a tab field; last-field
  runtime keys and near-EOF rejected rows use the existing path.
- Normal kept rows keep exact slice storage and final filter semantics.
- Next: extend the tight rejection finish to newline-field rejections and
  validate SF10 runtime gains.
