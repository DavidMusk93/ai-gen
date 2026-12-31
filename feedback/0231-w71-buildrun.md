---
id: "0231"
title: "W71: run-aware direct domain join build loop"
status: done
priority: P1
area: [lane, join, direct, cache]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Process consecutive equal right keys as one run in the direct i32 domain join build loop: update heads/counts once per run, preserve exact next-chain order and max_chain accounting."
compat: "Run batching is mathematically identical to per-row chain prepend and count/max_chain updates; non-selected i32/date direct build path only, generic/selected fallback unchanged."
---

# W71: run-aware direct domain join build loop

## Summary

- W67 direct build loop updated heads/counts for every right row; partsupp
  keys arrive in sorted runs (4 rows per partkey at SF10) causing repeated
  head/count read-modify-writes for the same slot.
- W71 batches consecutive equal keys into a run: chain next pointers still
  prepend each row in order, but heads[slot], counts[slot] and max_chain are
  committed once per run.
- Measured on ssh v41 (128-core, taskset -c 10, 11 alternating rounds):
  SF10 q16 node6 61.25 -> 53.81 ms (-12.15%), total CPU 399.1 -> 392.0 ms
  (+1.78%); SF1 node6 6.35 -> 5.60 ms (-11.8%), total CPU 47.9 -> 47.1 ms
  (+1.67%).
- Final binary SHA-256:
  b3d9f1c14ca5eaa52c82a7c1e88be1b1cd6528372da22a02f56e837ec34dd145.
- Changed executable C lines covered 15/15 (100%).

## Geometry

```text
+---------------------------+
| sorted equal-key run      |
+---------------------------+
              |
              v
+---------------------------+
| sequential next chain     |
+---------------------------+
              |
              v
+---------------------------+
| one head/count commit     |
+---------------------------+
```

## Evidence

| Check                  | Result                      |
| ---------------------- | --------------------------- |
| v41 SF10 q16 node6     | 61.25 -> 53.81 ms (-12.15%) |
| v41 SF10 q16 total CPU | 399.1 -> 392.0 ms (+1.78%)  |
| v41 SF1 q16 node6      | 6.35 -> 5.60 ms (-11.8%)    |
| v41 SF1 q16 total CPU  | 47.9 -> 47.1 ms (+1.67%)    |
| Changed-line coverage  | 15/15 (100.0%)              |

## Decision log

| Observation                        | Decision                                |
| ---------------------------------- | --------------------------------------- |
| Consecutive equal keys share slot  | Batch run updates to heads/counts       |
| Chain order must stay newest-first | Prepend each row into local head in run |
| max_chain monotonic                | Check final run length once             |

## Verification gates

- Executed ssh v41 make test passed and make test-filc passed with filc-sdk;
  local make test and make test-filc passed.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed C line coverage 15/15 (100%) via gcov.

## Boundaries and next

- Run-aware path applies only direct_mode, !right->selection, I32/DATE key;
  generic and selected paths unchanged.
- Next: q16 raw scan or q21 merge/group hotspots separately.