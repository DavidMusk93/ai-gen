---
id: "0212"
title: "W52: evaluate static raw filter field leaves early and reuse tight rejected-row finish"
status: done
priority: P0
area: [raw, static_filter, scan, pipeline, cache]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Evaluate grouped static raw filter leaves on field text as each field delimiter is reached, then skip slice storage and finish rejected rows through the tight cross-chunk delimiter loop."
compat: "Static filter parse/compare semantics, malformed-field unknown behavior, CR trimming on last fields, runtime precheck, final raw_filter_keep and error boundaries remain unchanged."
---

# W52: evaluate static raw filter field leaves early and reuse tight rejected-row finish

## Summary

- Static raw fast-filter leaves were previously evaluated only in
  `raw_filter_keep` at row end, after every field slice was built. W52 builds a
  per-column leaf mask and prechecks each field's text as soon as its delimiter
  is reached, using the same parse/compare rules as `raw_filter_keep`.
- Rejected static-filter rows reuse the W51 tight rejected-row loop to finish
  remaining fields/newline across 64-byte refills without slice storage; last
  field prechecks trim a trailing CR before text parsing and still store the
  CR-stripped slice only for survivors.
- Malformed fields return unknown (keep) from the precheck so the exact final
  filter/error behavior stays unchanged; runtime and static prechecks compose.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-static-early-skip-2026-12-30/paired-ab.json:
  q6 SF1 execute +4.30% total +2.21%, SF2 execute +8.48% total +11.08%;
  q15 SF1 execute +1.24% total +3.47%; q14 SF1 execute -4.74% total +1.07%;
  q17 SF1 execute +0.71%; q19 SF1 execute -3.15% total -2.23%.
- No-oracle CPU medians confirmed q6 +9.63%; q14 CPU minimum neutral, q17
  neutral and q19 +0.21%/+1.55% minimum, indicating guard paired noise.
- All 44 SF1/SF2 raw mirrors exact with final binary
  30839406aedbeb41214a9075afcbb0fa4457aa3e6b7d343ede44f7163145cedc.
- Changed-line coverage is 84/84 executable changed C lines (100.0%).

## Geometry

```text
+------------------------------------------------------+
| old static raw filter path                           |
| scan all fields and slices then filter at row end    |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new static raw filter path                           |
| precheck field text and tight-skip rejected rows     |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation        | Paired exec | Total elapsed |
| ----- | ----- | --------------------- | ----------: | ------------: |
| q6    | sf1   | static early precheck | +4.30%      | +2.21%        |
| q6    | sf2   | static early precheck | +8.48%      | +11.08%       |
| q14   | sf1   | static early precheck | -4.74%      | +1.07%        |
| q15   | sf1   | static early precheck | +1.24%      | +3.47%        |
| q17   | sf1   | runtime guard         | +0.71%      | -2.97%        |
| q19   | sf1   | layout guard          | -3.15%      | -2.23%        |

- q6 SF2 execute median 396.9 -> 352.7 ms; CPU median 197.6 -> 182.2 ms.
- Q6 leaves date range on field 0 reject ~86% rows immediately, avoiding
  remaining field slice storage and row-end filter work.
- Guard CPU minima were neutral for q14/q17 and positive for q19.

## Decision log

| Observation                                              | Decision                                                                |
| -------------------------------------------------------- | ----------------------------------------------------------------------- |
| Static fast leaves are flat AND comparisons              | Build leaf column mask and evaluate grouped column leaves per field     |
| Malformed field must remain unknown for exact error path | Text precheck returns keep on parse failure; final filter still runs    |
| Rejected rows still need exact field count validation    | Reuse W51 FILTER_REJECT_ROW tight cross-chunk loop                      |
| Last-field slices trim CR before use                     | Trim value_end before precheck; FILTER_STORE_SLICE keeps strip_cr logic |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, check-public-tree,
  git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 84/84 (100.0%) measured with gcov over test_raw.

## Boundaries and next

- Applies only to fast-supported flat numeric/date raw filter leaves; right
  column comparisons and unsupported predicates keep the existing fallback.
- Added op fixture covers I64/I32/DATE/DEC2 precheck ops EQ/NE/LT/GT/GE/LE.
- Next: validate W52 on SF10 q6 and extend early field checks to string clauses.
