---
id: "0207"
title: "W46: skip payload slice macro work on rejected runtime rows in raw scan"
status: done
priority: P0
area: [raw, runtime_filter, scan, pipeline, cache]
created: 2026-12-29
updated: 2026-12-29
target_gain: "After runtime early_reject is set, bypass FILTER_STORE_SLICE macro pointer/CR work on remaining tab fields, keeping only delimiter validation and row counters until newline."
compat: "Runtime early rejection, field-count validation, kept-row slicing and all query answers are unchanged; only rejected rows skip payload slice macro work."
---

# W46: skip payload slice macro work on rejected runtime rows in raw scan

## Summary

- W44 set early_reject after the runtime key field but still invoked the
  FILTER_STORE_SLICE macro for every remaining field of rejected rows; the
  macro computed slice pointers and CR trimming before checking early_reject.
- W46 checks early_reject before calling the macro on tab/newline fields,
  keeping tab/newline validation, field counters, total_rows and newline reset.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-runtime-skip-rejected-macro-2026-12-29/paired-ab.json:
  q17 SF1 execute +18.00% total +14.78%; q9 execute +4.47% total +5.04%;
  q18 execute +4.40% total +2.69%.
- All 44 SF1/SF2 raw mirrors exact with final binary
  23a79cc962ac68d26fc8a03f08a57422f97becbeec5dd593052199ca963742df.
- Changed-line coverage is 8/8 executable changed C lines (100.0%).

## Geometry

```text
+------------------------------------------------------+
| old rejected row loop                                |
| macro pointers computed then discarded per tab       |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new rejected row loop                                |
| early_reject guard skips payload slice macro         |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation      | Paired exec | Total elapsed |
| ----- | ----- | ------------------- | ----------: | ------------: |
| q9    | sf1   | skip rejected macro | +4.47%      | +5.04%        |
| q17   | sf1   | skip rejected macro | +18.00%     | +14.78%       |
| q18   | sf1   | skip rejected macro | +4.40%      | +2.69%        |

- All 44 SF1/SF2 raw mirrors exact with final binary.
- q17 execute median 129.4 -> 106.4 ms; q9 322.6 -> 301.5 ms; q18 169.4 -> 165.9 ms.

## Decision log

| Observation                                                  | Decision                                                              |
| ------------------------------------------------------------ | --------------------------------------------------------------------- |
| FILTER_STORE_SLICE computed values before early_reject check | Guard macro call with !early_reject in both tab and newline branches  |
| Rejected row still needs field validation and row count      | Keep delimiter/error checks, field increments, total_rows macro reset |
| Kept row behavior must stay exact                            | Only rejected rows skip macro; kept rows store all payload slices     |

## Verification gates

- make test, make test-filc, lint-docs, check-public-tree, git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 8/8 (100.0%).

## Boundaries and next

- Applies only after runtime early_reject is true; non-runtime and kept rows
  follow the original field path unchanged.
- Next: continue eliminating rejected-row overhead in raw scan and validate
  W44/W46 gains on SF2/SF100.
