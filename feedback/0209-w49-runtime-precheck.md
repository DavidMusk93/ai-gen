---
id: "0209"
title: "W49: precheck runtime key field text before storing kept slice"
status: done
priority: P0
area: [raw, runtime_filter, scan, pipeline, cache]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Evaluate runtime key membership from field text before FILTER_STORE_SLICE so rejected rows skip slice construction; kept rows still store the exact slice and rerun the final filter."
compat: "Runtime rejection semantics, field text parsing, CR trimming on last fields, slice values for kept rows, field-count validation and all query answers are unchanged."
---

# W49: precheck runtime key field text before storing kept slice

## Summary

- W44/W46 rejected runtime rows after their key field and skipped later
  payload slices, but still stored the runtime key slice before checking
  membership; rejected rows then discarded that slice.
- W49 adds `raw_runtime_text_keep` over the key field bytes and checks it
  before `FILTER_STORE_SLICE`. Rejected rows skip the key slice store; kept
  rows store the exact slice and still rerun the final filter. Last-field
  runtime keys strip a trailing CR before the precheck.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-runtime-precheck-2026-12-30/paired-ab.json:
  q17 SF1 execute +14.92% total +13.98%, SF2 execute +20.16% total +19.21%;
  q9 SF1 execute +3.06%, SF2 execute +8.57% total +10.99%; q18 SF1 execute
  +3.84%, SF2 execute +2.29%; q4 SF1 +16.65%/+13.66%; q3 SF1 +7.22%/+9.52%;
  q8 SF1 +0.81%/-0.10%.
- All 44 SF1/SF2 raw mirrors exact with final binary
  42b2044c77620223a6fe6bc773d4e4e670f6a963def2aa8065129ddb53f0ee3b.
- Changed-line coverage is 22/22 executable changed C lines (100.0%).

## Geometry

```text
+------------------------------------------------------+
| old runtime key field path                           |
| store key slice then unpack and check bitmap         |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new runtime key field path                           |
| check key field text then store only kept slice      |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation   | Paired exec | Total elapsed |
| ----- | ----- | ---------------- | ----------: | ------------: |
| q3    | sf1   | runtime precheck | +7.22%      | +9.52%        |
| q4    | sf1   | runtime precheck | +16.65%     | +13.66%       |
| q9    | sf1   | runtime precheck | +3.06%      | +0.18%        |
| q9    | sf2   | runtime precheck | +8.57%      | +10.99%       |
| q17   | sf1   | runtime precheck | +14.92%     | +13.98%       |
| q17   | sf2   | runtime precheck | +20.16%     | +19.21%       |
| q18   | sf1   | runtime precheck | +3.84%      | +0.55%        |
| q18   | sf2   | runtime precheck | +2.29%      | +6.15%        |

- q17 SF1 execute median 109.8 -> 90.4 ms; q17 SF2 212.6 -> 170.0 ms;
  q4 SF1 146.1 -> 124.5 ms; q9 SF2 627.0 -> 558.2 ms.
- SF1 runtime-query guard screen also improved q2, q5, q10, q11 and q20;
  q3/q8 11-round reruns were +7.22% and +0.81% execute.

## Decision log

| Observation                                               | Decision                                                               |
| --------------------------------------------------------- | ---------------------------------------------------------------------- |
| Rejected rows stored then discarded the runtime key slice | Precheck field text before FILTER_STORE_SLICE                          |
| Kept rows and final filter need exact slices and parsing  | Store slice only on precheck pass; rerun exact filter as before        |
| Last field slices trim CR before use                      | Trim runtime_end before precheck, keep FILTER_STORE_SLICE CR stripping |
| Slice-based final check is still needed for exactness     | raw_runtime_slice_keep shares raw_runtime_text_keep                    |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, check-public-tree,
  git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 22/22 (100.0%) measured with gcov over test_raw.

## Boundaries and next

- Applies only when runtime_active is set in filtered raw tile scans; non-runtime
  and kept rows preserve slice values and final filter behavior.
- Synthetic last-field runtime test covers rejected, kept and CR-trimmed rows.
- Next: measure SF10 runtime queries and continue skipping rejected-row work.
