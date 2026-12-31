---
id: "0244"
title: "W84: host-probe join fast paths and JIT-free plan preparation"
status: done
priority: P0
area: [jit, compile, join, host, fairness, memory]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Skip JIT engine/codegen for plans whose joins are covered by host probes, compile skipped join probes lazily on sample fallback, and add host LEFT join support; fair default single-thread wall q22 -8.91%, q13 -7.52%, q21 -5.96%, q16 -1.69%."
compat: "Dense join fallback still lazily compiles the exact JIT probe when host sample declines; outputs match W83 for all 22 SF1 queries and SF10 q16; no-JIT plans zero engine and ledger target safely."
---

# W84: host-probe join fast paths and JIT-free plan preparation

## Summary

- Instrumented lane_prepare showed jitkit_add_module dominates prepare cost:
  q22 15.0/19.3ms, q19 20.6/22.5ms, q21 ~15ms, q1 9.5ms, q16 8ms, q13 5ms
  even though codegen itself is ~0.1-0.3ms.
- W84 adds host LEFT join apply, exports host-probe support predicate, skips
  emitting/looking up JIT join probes when host probe covers the join, skips
  the LLVM engine/module entirely when lane_plan_needs_jit is false, and
  lazily compiles a single probe module if dense sample fallback needs JIT.
- Fair v41 default single-thread (5 alternating rounds, taskset core 10,
  wall and wait4 total CPU): q22 59.5->54.2ms (-8.91%), q13 98.4->91.0ms
  (-7.52%), q21 301.9->283.9ms (-5.96%), q16 391.2->384.6ms (-1.69%);
  q1/q6/q19 neutral within noise; total CPU tracks wall; maxRSS neutral or
  lower. All 22 local SF1 outputs and v41 seven outputs match byte for byte.
- Changed instrumented C line coverage: 159/176 (90.3%) across q1/q6/q9/q13/
  q16/q19/q21/q22 local runs.

## Geometry

```text
+------------------------------+
| lane prepare                 |
+------------------------------+
               |
               v
+------------------------------+
| skip or emit needed          |
+------------------------------+
```

## Evidence

| Check                 | Result                                   |
| --------------------- | ---------------------------------------- |
| SF1 q22 wall          | 59.5 -> 54.2 ms (-8.91%)                 |
| SF1 q13 wall          | 98.4 -> 91.0 ms (-7.52%)                 |
| SF1 q21 wall          | 301.9 -> 283.9 ms (-5.96%)               |
| SF10 q16 wall         | 391.2 -> 384.6 ms (-1.69%)               |
| SF1 q1/q6/q19         | -0.43% / +0.70% / +0.46% neutral         |
| Exact outputs         | 22/22 local SF1 + 7/7 v41 byte-identical |
| Changed-line coverage | 159/176 (90.3%)                          |

## Decision log

| Observation                               | Decision                             |
| ----------------------------------------- | ------------------------------------ |
| add_module dominates prepare              | Avoid JIT when host handles all      |
| Host probe already covers inner/semi/anti | Add LEFT host apply and skip JIT     |
| Dense probes still prefer JIT on fallback | Lazy single-probe module on fallback |
| No-JIT lanes need safe teardown/target    | Guard engine-dependent reads         |

## Verification gates

- Local and v41 make test / make test-filc passed; all outputs exact.
- Coverage run over q1/q6/q9/q13/q16/q19/q21/q22 local queries; 159/176
  changed executable lines covered.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipts under docs/receipts/sf1-jitless-2026-12-31/fair-ab.json.

## Boundaries and next

- Host LEFT join declines join_filter runtime case to lazy JIT fallback;
  dense joins keep JIT fallback performance and correctness.
- Next: reduce remaining host-covered JIT filter/group preparation where
  behavior can be validated exact on all 22 queries.
