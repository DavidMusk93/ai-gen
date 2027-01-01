---
id: "0248"
title: "W88: keyed expression groups and compact ship-date scanner"
status: done
priority: P1
area: [group, host, jit, raw, compact-lazy, fairness, memory]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Allow single-key/single-expression-aggregate host groups with dense accumulator and remove JIT preparation for q15-like plans, plus a dedicated compact-lazy skip/STR/DATE3 scanner; fair v41 wall q15 -7.48% with maxRSS -5.2%, q12 -3.80%."
compat: "Keyed expression host groups only accept one numeric key and one compilable expression aggregate; multi-aggregate or non-numeric keyed expressions keep JIT. Compact ship-date scanner requires one leading skip plus STR and three DATE fields; other layouts keep existing paths; all 22 local SF1 and 12 v41 outputs match W87 byte for byte."
---

# W88: keyed expression groups and compact ship-date scanner

## Summary

- W87 fair profiles still paid JIT module preparation for q15 because its
  single numeric key group used a DIFF_MUL expression aggregate, and paid
  generic compact-lazy scanner dispatch for q12's leading-skip shipmode+3-date
  lineitem layout.
- W88 extends host groups to single-key, single expression aggregates when
  the key is numeric and the aggregate compiles as a host expression, adding
  a dense per-domain accumulator for the direct numeric-key case. The same
  wave adds a dedicated compact-lazy scanner for the leading-skip STR/DATE3
  layout, preserving row offsets and lazy decode.
- Fair v41 default single-thread (7 alternating rounds, taskset core 10,
  wall and wait4 total CPU) on 12 queries: SF1 q15 wall 130.6 -> 120.8 ms
  (-7.48%) with maxRSS 249.1 -> 236.2 MB (-5.2%); SF1 q12 wall 289.6 ->
  278.6 ms (-3.80%); the other ten queries stay neutral within noise.
- All 22 local SF1 outputs and 12 v41 outputs match W87 byte for byte.
  Changed instrumented executable C lines: 207/228 (90.8%).
- Rejected experiments kept out: compact year/month date table regressed
  date-heavy queries 1.8-3.4%; all-active I32_I32 and I32_I32_STR tile
  scanners were neutral (q13 -0.45%, q16 +0.13%) and were removed.

## Geometry

```text
+------------------------------+
| single numeric key group     |
+------------------------------+
               |
               v
+------------------------------+
| one host expression aggregate|
+------------------------------+
               |
               v
+------------------------------+
| dense accumulator + no JIT   |
+------------------------------+
```

## Evidence

| Check                 | Result                                     |
| --------------------- | ------------------------------------------ |
| SF1 q15 wall          | 130.6 -> 120.8 ms (-7.48%)                 |
| SF1 q15 maxRSS        | 249.1 -> 236.2 MB (-5.2%)                  |
| SF1 q12 wall          | 289.6 -> 278.6 ms (-3.80%)                 |
| Other ten queries     | neutral within noise                       |
| Total process CPU     | tracks wall on q15/q12                     |
| Exact outputs         | 22/22 local SF1 + 12/12 v41 byte-identical |
| Changed-line coverage | 207/228 (90.8%)                            |

## Decision log

| Observation                               | Decision                                |
| ----------------------------------------- | --------------------------------------- |
| q15 JIT compile pays for keyed expr group | Allow single-key single expr host group |
| q15 key domain dense and rows >=4x span   | Dense per-domain expression accumulator |
| q12 compact layout skip+STR+DATE3         | Dedicated compact-lazy scanner          |
| Compact date table regressed 1.8-3.4%     | Revert; keep 9.6 KB table               |
| I32/I32 and I32/I32/STR scanners neutral  | Remove to keep code surface small       |

## Verification gates

- Local and v41 make test passed; v41 make test-lane passed.
- Added test_raw compact ship-date fixtures (CRLF, EOF partial, invalid date,
  short row, trailing field) and test_rel_kernel keyed expression group
  fixture compared against reference output with host/domain profile checks.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipts under docs/receipts/sf1-keyedexpr-2027-01-01/fair-ab.json.

## Boundaries and next

- Keyed expression host groups require group_count=1, aggregate_count=1,
  a non-string column key, and a compilable host expression; complex keyed
  expressions and multi-aggregate keyed groups remain JIT.
- Next: broad reusable heuristic-ridge model/skill refresh from nmem practice
  and further compact-lazy multi-active scanners.
