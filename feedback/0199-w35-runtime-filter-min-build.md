---
id: "0199"
title: "W35: lower runtime join bitmap build floor to 32 rows for tiny filtered builds"
status: done
priority: P0
area: [fullchain, scan, join, runtime-filter, bitmap, admission, cache, memory]
created: 2026-12-29
updated: 2026-12-29
target_gain: "Lower the runtime join-key bitmap minimum build from 256 to 32 rows while keeping the 16x skew guard, enabling tiny filtered builds like q18's 57-row group to prefilter 1.5M probe rows with exact semantics."
compat: "Exact oracle, output order, profile fields and W33/W34 runtime bitmap semantics stay unchanged; only the minimum build row floor drops from 256 to 32 while 16x skew, 16M span and I32 single-key gates remain."
---

# W35: lower runtime join bitmap build floor to 32 rows for tiny filtered builds

## Summary

- W34's 16x skew guard protects dense quarter builds, but W33's 256-row
  minimum build floor still rejected q18's 57-row filtered group build while
  its orders probe stream is 1.5M rows.
- Lowering the build floor to 32 rows keeps the 16x skew guard and 16M span
  bounds unchanged, enabling tiny selective builds to attach their 1-bit
  runtime bitmap to the raw filtered scan.
- q18 orders scan now keeps 56-57 rows from 1.5M on `scan_runtime_filter=1`
  and runs the orders scan in about 25 ms instead of about 47 ms, while exact
  joins and chain filters stay unchanged.
- Alternating paired runs, core 31, 11 rounds, exact oracle verified on every
  timed run; receipt under
  `docs/receipts/sf1-runtime-filter-min-build-2026-12-29/paired-ab.json`:
  q18 SF1 execute `194.1 -> 153.5 ms` (paired `+12.86%`, total `+21.26%`),
  q18 SF2 `380.6 -> 329.8 ms` (`+11.64%`, total `+12.33%`).
  q17 SF1 guard nodes and runtime flags are identical (orders/lineitem scans
  unchanged), with noisy paired execute `-2.85%` and total `-1.10%`.

## Geometry

```text
+------------------------------------------------------+
| runtime bitmap admission                             |
| build >= 32, span <= 16M, probe >= 16x build         |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| tiny filtered build keys: q18 57-row group           |
| 1-bit bitmap <= 2 MB in raw scan arena               |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| q18 orders scan keeps 56-57 of 1.5M rows             |
| exact join and aggregation stay unchanged            |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation             | Old -> new        | Paired exec benefit | Total elapsed |
| ----- | ----- | -------------------------- | ----------------- | ------------------: | ------------: |
| q17   | sf1   | runtime bitmap guard check | 185.4 -> 188.8 ms | noisy -2.85%        | -1.10%        |
| q18   | sf1   | runtime bitmap build floor | 194.1 -> 153.5 ms | +12.86%             | +21.26%       |
| q18   | sf2   | runtime bitmap build floor | 380.6 -> 329.8 ms | +11.64%             | +12.33%       |

- One alternating profile pass, core 31: q18 orders scan `46.8 -> 25.1 ms`
  with `scan_runtime_filter=1` and 56 kept rows; q18 lineitem scan stayed
  91.9 ms; q17 scans and group nodes stayed unchanged with runtime filter 0.
- Policy boundary tests cover 32-row minimum admission, 31-row rejection and
  q18's 57-row build shape; W33 16x fixture and W32/W34 guards remain.

## Decision log

| Observation                                                                                          | Decision                                                                            |
| ---------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------- |
| q18 filtered group build has 57 rows while orders probe has 1.5M rows (26k skew)                     | Lower runtime bitmap minimum build from 256 to 32 rows while keeping 16x skew guard |
| Tiny build floor had excluded all builds below 256 even when bitmap span fit <=16M and skew was huge | Use build-row floor 32 with existing 16M span and 16x skew gates                    |
| W34 dense quarter q7 remains rejected at 4x skew and W33 selective q4/q8/q9/q10/q3 stay above 16x    | Keep skew and span gates; only reduce minimum build floor                           |
| q17 guard runs show identical node paths and flags; paired ratio negative is noise                   | Record guard result and avoid attributing it to code change                         |

## Rejected during W35

- Removing the minimum build floor entirely: zero/tiny builds would spend more
  on bitmap setup and filtered-scan overhead than they save; 32 rows keeps
  bitmap setup bounded.
- Reverting W34 16x skew guard: q7 quarter-density regression would return.
- Raising runtime bitmap max span or adding I64/date keys: unrelated to q18's
  tiny filtered build and would widen risk without evidence.

## Verification gates

- `make test`, `make test-lane`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py`, `git diff --check`.
- All 44 TPC-H raw mirrors pass exact oracle with the candidate binary.
- `code-lint` 0 findings on changed C/Python files, `nmem-lint` valid, PR CI
  gates pass.

## Boundaries and next

- Runtime join-key bitmap admission requires I32 single key, build 32+, probe
  >= 16x build, span <= 16M; profile and fullchain semantics unchanged.
- Tiny filtered builds now share the same raw bitmap path; dense quarter builds
  still decline to typed scan.
- Next targets: scan delimiter/parse kernel and filtered-scan compaction with
  explicit paired proof.
