---
id: "0206"
title: "W44: early runtime join-key bitmap reject in raw scan with payload slice skip"
status: done
priority: P0
area: [raw, runtime_filter, scan, cache, pipeline]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Check runtime join-key bitmap membership immediately after the runtime key field is delimited, skip storing later payload slices for rejected rows, and still run the exact final filter for kept rows."
compat: "Runtime bitmap membership, range checks, scalar fallback, final filter semantics and all query answers are unchanged; only when the runtime key field is delimited can rejected rows skip later slice writes."
---

# W44: early runtime join-key bitmap reject in raw scan with payload slice skip

## Summary

- Runtime filtered scans stored slices for every mapped payload column on all
  rows, then rejected almost all rows at the end via the bitmap check.
- The filtered tile scanner now checks runtime bitmap membership immediately
  after the runtime key field is delimited; rejected rows skip storing later
  payload slices while delimiter scanning continues, and kept rows still run
  raw_filter_keep with the final filter.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-runtime-early-reject-2026-12-29/paired-ab.json:
  q17 SF1 execute +14.37% (total +7.45%); q18 SF1 execute +5.18% (total +1.06%);
  q9 SF1 execute +6.79% (total +9.01%).
- All 44 SF1/SF2 raw mirrors exact with final binary
  25351eab8bc99b9b697bc068f4d8a1eac5dfc07a54f1a7e8fccefb5930ab1b20.
- Changed-line coverage is 24/25 executable changed C lines (96.0%).

## Geometry

```text
+------------------------------------------------------+
| old filtered runtime scan                            |
| store all payload slices -> reject at row end        |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new filtered runtime scan                            |
| key field delimited -> bitmap reject -> skip slices  |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation       | Paired exec | Total elapsed |
| ----- | ----- | -------------------- | ----------: | ------------: |
| q9    | sf1   | early runtime reject | +6.79%      | +9.01%        |
| q17   | sf1   | early runtime reject | +14.37%     | +7.45%        |
| q18   | sf1   | early runtime reject | +5.18%      | +1.06%        |

- Exact oracle verified every timed run and all 44 SF1/SF2 raw mirrors.
- q17 scan node dropped from about 101ms to 93ms; q9 scan from about 176ms to 158ms.

## Decision log

| Observation                                                                  | Decision                                                                         |
| ---------------------------------------------------------------------------- | -------------------------------------------------------------------------------- |
| Runtime filter keeps tiny row fraction but scanner stores all payload slices | Check bitmap right after key field delimiter and skip later slices               |
| Key field may not be first/last in schema                                    | Trigger only when runtime key field is delimited in the field loop               |
| Kept rows must retain exact leaf filter behavior                             | Keep final raw_filter_keep for kept rows; rejected rows bypass it                |
| Side effects across rejected rows                                            | Row slices are overwritten by the next kept row; rejected rows never copy slices |

## Verification gates

- make test, make test-lane, make test-filc, lint-docs, check-public-tree,
  git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 24/25 (96.0%).

## Boundaries and next

- Only rows rejected by the runtime bitmap skip later payload slices; rows
  passing the early check still execute the final filter and copy all slices.
- Next: validate SF2/SF100 q17/q18 with early reject and continue raw scan
  pipeline/cache tuning.
