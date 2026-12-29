---
id: "0198"
title: "W34: restore 16x skew guard for runtime join scan bitmaps"
status: done
priority: P0
area: [fullchain, scan, join, runtime-filter, bitmap, admission, cache, memory]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Tighten runtime join-key scan bitmap admission from 4x to 16x probe/build skew so dense-build streams keep typed scanning and avoid filtered-scan overhead while selective q4/q8/q9/q10/q3 bitmaps stay active."
compat: "Exact oracle, output order, profile field names and W33 runtime bitmap semantics stay unchanged; only the skew admission threshold increases to 16x; dense-build quarter shapes like q7 decline to the typed scan path."
---

# W34: restore 16x skew guard for runtime join scan bitmaps

## Summary

- W33 admitted runtime join-key bitmaps at 4x probe/build skew. Paired checks
  found q7's quarter-density build (1.5M orders vs 6M lineitem) passed that
  threshold, turning a 156 ms typed scan into a 260 ms raw filtered scan and
  regressing q7 by about half relative to W31.
- Runtime filter admission now requires at least 16x probe/build skew
  (`AIGEN_REL_JOIN_RUNTIME_FILTER_MIN_SKEW`). q7 declines to the typed path
  while selective q4/q8/q9/q10/q3 shapes remain far above 16x and keep their
  W33 bitmaps.
- Skew gates, 44 mirror exactness, profile field and fullchain regime semantics
  are unchanged; policy boundary tests cover 16x and 8x skew plus the q7 quarter
  shape, and the W32 sorted semi fixture returns to the typed path expectation.
- Alternating paired runs, core 31, 11 rounds, exact oracle verified on all
  timed runs; receipt under
  `docs/receipts/sf1-runtime-filter-skew-guard-2026-12-29/paired-ab.json`:
  q7 SF1 execute `339.0 -> 253.0 ms` (paired `+25.42%`, total `+23.72%`),
  q7 SF2 `661.7 -> 510.1 ms` (`+23.96%`, total `+21.89%`).
- Guard reruns on unchanged runtime targets: q3 SF1 execute
  `172.0 -> 164.3 ms` (paired `+3.40%`, total `+4.48%`); q4 SF1 behavior
  identical with median execute `135.4 -> 133.8 ms`, total `+0.73%` while
  paired ratio was noisy at `-2.86%` (node scan/join counts unchanged).

## Geometry

```text
+------------------------------------------------------+
| runtime bitmap admission                             |
| build >= 256, span <= 16M, probe >= 16x build        |
+------------------------------------------------------+
             |                           |
             v selective                 v dense quarter
+--------------------------+  +------------------------+
| raw bitmap filtered scan |  | typed scan path        |
| q4/q8/q9/q10/q3          |  | q7 stays fast          |
+--------------------------+  +------------------------+
```

## Evidence

| Query | Scale | Implementation       | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | -------------------- | ----------------- | ------------------: | ------------: |
| q3    | sf1   | runtime bitmap check | 172.0 -> 164.3 ms | +3.40%              | +4.48%        |
| q4    | sf1   | runtime bitmap check | 135.4 -> 133.8 ms | noisy -2.86%        | +0.73%        |
| q7    | sf1   | runtime bitmap guard | 339.0 -> 253.0 ms | +25.42%             | +23.72%       |
| q7    | sf2   | runtime bitmap guard | 661.7 -> 510.1 ms | +23.96%             | +21.89%       |

- One alternating profile pass, core 31: q7 lineitem scan `259.9 -> 105.7 ms`
  with `scan_runtime_filter` returning `1 -> 0`; q4 scan stayed `87.3 ->
  88.3 ms` with the same 229,614 kept rows; q3 scan stayed runtime-active with
  the same 30,510 kept rows.

## Decision log

| Observation                                                                                             | Decision                                                                                                  |
| ------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------- |
| q7 build 1.5M orders vs 6M lineitem probe passed 4x skew and slowed typed scan 156 to 260 ms            | Raise runtime bitmap skew guard to 16x so quarter-density builds decline to typed scans                   |
| q4/q8/q9/q10/q3 build/probe ratios are far above 16x and W33 wins rely on them                          | Keep 16M span and 256 row build gates unchanged; verify guards with paired runs                           |
| W32 sorted semi fixture ratio4 now declines runtime bitmap                                              | Restore fixture expectation to typed scan profile; W33 synthetic 16x fixture still exercises runtime path |
| Dense runtime filtering stores per-row slices across all columns and costs more than typed compact lazy | Decline high-density build shapes; reserve runtime bitmaps for clearly selective streams                  |

## Rejected during W34

- Lowering bitmap span or key type gates: unaffected by q7 density and would
  shrink W33 coverage; keep 16M/2 MB bounds.
- Keeping 4x skew and adding filtered-scan compaction: raw filtered slicing
  overhead at quarter density is fundamental; a simple selectivity guard is
  simpler and safer.
- Removing W33 runtime filter entirely: q4/q8/q9 paired gains remain large and
  selective shapes stay well above 16x.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary.
- `code-lint` 0 findings on changed C/Python files, `nmem-lint` valid, PR CI
  gates pass.

## Boundaries and next

- Runtime join-key bitmap admission requires I32 single key, build 256+, probe
  >= 16x build, span <= 16M; profile and fullchain semantics unchanged.
- Typed scan path handles dense quarter builds like q7; selective bitmaps keep
  W33 gains.
- Next targets: scan delimiter/parse fusion and filtered-scan compaction only
  if paired evidence justifies them.
