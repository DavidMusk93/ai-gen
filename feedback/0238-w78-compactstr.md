---
id: "0238"
title: "W78: compact lazy string-slice scanner with SDS skip runs"
status: done
priority: P1
area: [raw, scan, lazy, simd, pipeline]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Dispatch compact-lazy raw tiles whose active columns are all strings to a specialized slice scanner that batches skipped fields with BMI2 PDEP and line-mask validation, cutting q19 SF1 total CPU by 8.32%."
compat: "Tile metadata, row offsets, CR stripping, field-count errors and slice values are unchanged; fallback loop handles non-BMI2 hosts, clang/filc keep scalar clearing, and non-string active lazy readers keep the generic tile scanner."
---

# W78: compact lazy string-slice scanner with fast skip runs

## Summary

- q19 lineitem uses compact lazy mode: four numeric fields are skipped
  (RAW_FIELD_SKIP) and only two string slice fields are materialized, yet
  the generic tile scanner still walks every delimiter with per-field
  dispatch. Raw scan was ~143 ms of ~188 ms q19 execution.
- W78 dispatches compact-lazy readers whose active fields are all STR to a
  dedicated slice scanner. It precomputes skip runs, consumes skipped
  delimiters in O(1) via BMI2 PDEP (scalar fallback for non-BMI2 and
  clang/filc), validates tabs/newlines against a parallel line mask, and
  stores active string slices directly without raw_store_field dispatch.
- v41 clean host (128 cores, taskset -c 10, 11 alternating rounds):
  SF1 q19 205.82 -> 188.70 ms (-8.32%); q21 -0.04%, q1 -0.30%, q6
  +0.13%, q13 -0.03%, q22 -0.23%, SF10 q16 +0.51% (neutral/noise).
- Final local normal binary SHA-256:
  a8afbdcb89e1ad9da64a1b99ce7e71c753a46ec59a64648300d7327a99238c81.
- Changed instrumented executable C lines covered 14/14 (100.0%); new
  target-cloned scanner clone is exercised by q19 exact-output tests and
  added compact string slice fixtures.

## Geometry

```text
+-------------------------------+
| compact lazy tile row         |
| skip numeric, active strings  |
+-------------------------------+
                |
                v
+-------------------------------+
| skip-run batching + line mask |
+-------------------------------+
                |
                v
+-------------------------------+
| direct slice stores + offsets |
+-------------------------------+
```

## Evidence

| Check                  | Result                               |
| ---------------------- | ------------------------------------ |
| v41 SF1 q19 total CPU  | 205.82 -> 188.70 ms (-8.32%)         |
| v41 SF1 q19 raw node   | 143 -> 127 ms                        |
| v41 SF1 q21 total CPU  | 270.74 -> 270.63 ms (-0.04% neutral) |
| v41 SF1 q1 total CPU   | 269.56 -> 268.75 ms (-0.30%)         |
| v41 SF1 q6 total CPU   | 148.18 -> 148.37 ms (+0.13% neutral) |
| v41 SF1 q13 total CPU  | 77.97 -> 77.95 ms (-0.03% neutral)   |
| v41 SF1 q22 total CPU  | 44.62 -> 44.52 ms (-0.23%)           |
| v41 SF10 q16 total CPU | 369.95 -> 371.82 ms (+0.51% neutral) |
| Changed-line coverage  | 14/14 (100.0%)                       |

## Decision log

| Observation                           | Decision                              |
| ------------------------------------- | ------------------------------------- |
| q19 raw scan skips 4/6 numeric fields | Dedicated compact STR slice scanner   |
| Per-field skip branches cost CPU      | Batch skip runs with PDEP + line mask |
| BMI2 not portable everywhere          | Runtime guard + scalar fallback       |
| clang/filc must stay portable         | Inline asm guarded to GCC x86-64 only |
| Non-STR active lazy readers exist     | Keep generic tile_next fallback       |

## Verification gates

- Executed ssh v41 make test passed and make test-filc passed with filc-sdk;
  local make test and make test-filc passed.
- Added compact string slice fixtures covering generic-to-compact transition,
  long skip crossing chunks, trailing skip row-end, CR stripping and error
  field counts.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- All six SF1 query outputs match W77 baseline exactly.

## Boundaries and next

- Specializes compact lazy readers whose non-skip fields are all STR; other
  compact numeric/date readers keep the generic path. Next: extend batching
  to mixed active field types and consider wider raw skip heuristics.
