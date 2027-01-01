---
id: "0246"
title: "W86: host filter/group kernels remove LLVM preparation from more plans"
status: done
priority: P1
area: [host, jit, filter, group, fairness, memory]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Extend host filter/group coverage for wide numeric conjunctions, fast string prefix disjunctions, numeric expression filters, constant group keys and keyless expression aggregates; fair default single-thread q22 wall -26.59%, q6 wall -5.08%, q19 wall -1.59% with lower maxRSS."
compat: "Only structurally supported host predicates and aggregate expressions dispatch; slow or complex expressions keep the JIT path; runtime/filter/group fallback semantics stay intact; all 22 local SF1 and 12 v41 outputs match W85 byte for byte."
---

# W86: host filter/group kernels remove LLVM preparation from more plans

## Summary

- W85 prepare profile showed LLVM engine/module preparation still dominates
  fixed cost when any node lacks host coverage: q19 19.6 ms, q1 14.5 ms,
  q22 14.2 ms, q16 7.5 ms, q6 7.4 ms of lane prepare.
- W86 widens host kernels: wide numeric conjunctions compare int64 columns
  and constants, string prefix disjunctions use a fast two-byte path,
  bounded numeric expression filters cover arithmetic comparisons, host
  groups accept constant keys and keyless numeric aggregate expressions,
  and compact-lazy chunk accounting uses hardware popcount.
- Fair v41 default single-thread (7 alternating rounds, taskset core 10,
  wall and wait4 total CPU) on 12 queries: SF1 q22 wall 53.4 -> 39.2 ms
  (-26.59%) with maxRSS 104.8 -> 91.6 MB; SF1 q6 wall 159.3 -> 151.2 ms
  (-5.08%) with maxRSS 244.9 -> 233.4 MB; SF1 q19 214.2 -> 210.8 ms
  (-1.59%); the other nine queries stay neutral within noise.
- All 22 local SF1 outputs and 12 v41 outputs match W85 byte for byte.
  Changed instrumented executable C lines: 385/417 (92.3%) across host.c
  and lane.c; raw target-clone lines are excluded by gcov.

## Geometry

```text
+------------------------------+
| lane prepare nodes           |
+------------------------------+
               |
               v
+------------------------------+
| host filter/group coverage   |
+------------------------------+
               |
               v
+------------------------------+
| skip LLVM module if covered  |
+------------------------------+
```

## Evidence

| Check                 | Result                                     |
| --------------------- | ------------------------------------------ |
| SF1 q22 wall          | 53.4 -> 39.2 ms (-26.59%)                  |
| SF1 q22 maxRSS        | 104.8 -> 91.6 MB (-12.6%)                  |
| SF1 q6 wall           | 159.3 -> 151.2 ms (-5.08%)                 |
| SF1 q6 maxRSS         | 244.9 -> 233.4 MB (-4.7%)                  |
| SF1 q19 wall          | 214.2 -> 210.8 ms (-1.59%)                 |
| Other nine queries    | neutral within noise                       |
| Total process CPU     | tracks wall on q22/q6/q19                  |
| Exact outputs         | 22/22 local SF1 + 12/12 v41 byte-identical |
| Changed-line coverage | 385/417 (92.3%)                            |

## Decision log

| Observation                               | Decision                                   |
| ----------------------------------------- | ------------------------------------------ |
| Uncovered nodes force LLVM module compile | Expand host kernels for recurring patterns |
| q22 filter is OR of string prefixes       | Two-byte prefix host fast path             |
| q6 filter uses wide DEC2 conjunction      | Scalar wide conjunction path + SSE guard   |
| q6/q19 groups are keyless expression sums | Keyless expression aggregate host compile  |
| q22 group key is constant zero            | Constant numeric group key support         |
| q1/q16/q19 still hit slow complex ops     | Keep JIT for unsupported/slow forms        |

## Verification gates

- Local and v41 make test / make test-lane / make test-filc passed.
- Added host filter fixtures for wide conjunctions, prefix disjunctions,
  and numeric product/add/sub expression filters plus host group fixtures
  for constant keys and keyless product/diff-mul aggregates.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipts under docs/receipts/sf1-hostkernels-2026-12-31/fair-ab.json.

## Boundaries and next

- Host expression filters are limited to numeric arithmetic/comparison
  programs of at most 16 operations; string LIKE/disjunction conjunctions
  and complex OR trees stay on JIT. Keyed complex aggregate expressions
  also remain on JIT to avoid slow generic host loops.
- Next: optimize compact-lazy filtered/group paths and remaining host
  predicate shapes while keeping keyed host group loops fast.
