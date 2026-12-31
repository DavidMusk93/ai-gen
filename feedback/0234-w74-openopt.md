---
id: "0234"
title: "W74: hot-loop tuning for eager raw_open_impl scanner"
status: done
priority: P1
area: [raw, scan, eager, compiler]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Apply the existing RAW_HOT_OPT (O3+unroll-loops) and RAW_HOT_ALIGN attributes to raw_open_impl, the eager raw scanner used by unfused scan nodes, matching the already tuned streaming tile scanner."
compat: "Only compiler optimization attributes change; parser grammar, skip mask, eager column materialization, row count and errors are unchanged; non-GCC builds keep RAW_HOT_OPT empty as before."
---

# W74: hot-loop tuning for eager raw_open_impl scanner

## Summary

- Broad perf sampling on v41 (q1/q6/q13/q19/q21) showed raw scanning is the
  dominant CPU symbol: q21 aigen_raw_tile_next 52.8%, q16 eager raw_open_impl
  20.9% + tile_next 9.6%. Streaming tile scanner already used RAW_HOT_OPT
  (O3+unroll-loops) + RAW_HOT_ALIGN; eager raw_open_impl did not.
- W74 applies RAW_HOT_OPT RAW_HOT_ALIGN to raw_open_impl so unfused scan
  nodes (e.g. q16 partsupp, q13 orders) get the same inner-loop tuning.
- v41 clean host (128 cores,taskset -c 10,11 alternating rounds):
  SF10 q16 node4 99.01 -> 96.06 ms (-2.98%), total CPU 383.5 -> 379.8 ms
  (+0.97%); SF1 q13 node1 36.46 -> 36.20 ms, total CPU 81.0 -> 80.4 ms
  (+0.75%).
- Final binary SHA-256:
  139e14390d386f7c09daaf73178b3f5924b44607a6d8402d986a81ab649e6d58.
- Changed executable C line covered 1/1 (100%).

## Geometry

```text
+---------------------------+
| unfused raw scan node     |
+---------------------------+
              |
              v
+---------------------------+
| tuned raw_open_impl loop  |
+---------------------------+
              |
              v
+---------------------------+
| materialized columns      |
+---------------------------+
```

## Evidence

| Check                  | Result                     |
| ---------------------- | -------------------------- |
| v41 SF10 q16 node4     | 99.01 -> 96.06 ms (-2.98%) |
| v41 SF10 q16 total CPU | 383.5 -> 379.8 ms (+0.97%) |
| v41 SF1 q13 node1      | 36.46 -> 36.20 ms          |
| v41 SF1 q13 total CPU  | 81.0 -> 80.4 ms (+0.75%)   |
| Changed-line coverage  | 1/1 (100.0%)               |

## Decision log

| Observation                              | Decision                              |
| ---------------------------------------- | ------------------------------------- |
| tile_next already O3+unroll+align        | Apply same attrs to raw_open_impl     |
| Eager scanner handles unfused scan nodes | Verify q16 node4 and q13 node1 on v41 |
| Parser semantics must not change         | Attribute-only patch                  |

## Verification gates

- Executed ssh v41 make test passed and make test-filc passed with filc-sdk;
  local make test and make test-filc passed.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed C line coverage1/1 (100%) via gcov.

## Boundaries and next

- Applies to eager raw_open_impl only; streaming tile_next unaffected.
- Next: continue broad scopes from v41 perf profiles (raw delimiter loop, host
  filter, q21 merge/group, multi-query raw scan).
