---
id: "0227"
title: "W67: direct i32 key build loop for domain joins"
status: done
priority: P1
area: [lane, join, direct, cache]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Specialize the dense-domain direct join build loop for non-selected I32/DATE keys to load the key array directly instead of calling generic lane_join_key_value per build row."
compat: "Same heads/counts/next chain construction, max_chain accounting, domain bounds and probe semantics; selected, wide and non-i32 keys keep the generic loop."
---

# W67: direct i32 key build loop for domain joins

## Summary

- q16 node6 direct-domain join builds chains for 8M right rows (7.995M
  partsupp rows at SF10); generic build loop called lane_join_key_value per
  row with selection/type checks.
- W67 adds direct build loop for non-selected I32/DATE right keys: load key
  array directly, compute slot, update heads/next/counts/max_chain; generic
  loop handles all other cases.
- Measured on ssh v41 (128-core host, taskset -c 10, 11 alternating rounds):
  SF10 node6 65.16 -> 60.49 ms (-7.17%), total CPU 410.5 -> 406.0 ms
  (+1.11%); SF1 node6 6.83 -> 6.33 ms (-7.3%), total CPU 49.7 -> 48.4 ms
  (+2.62%).
- Final binary SHA-256:
  9fe1c9792d343a6557ef48e7f223463b2cc7da0c93ce76bb3baee651752f9bf2.
- Changed executable C lines covered 21/21 (100%) by q16 fixture.

## Geometry

```text
+---------------------------+
| right i32 key build rows  |
+---------------------------+
              |
              v
+---------------------------+
| direct slot chain update  |
+---------------------------+
              |
              v
+---------------------------+
| direct probe and copy     |
+---------------------------+
```

## Evidence

| Check                  | Result                     |
| ---------------------- | -------------------------- |
| v41 SF10 q16 node6     | 65.16 -> 60.49 ms (-7.17%) |
| v41 SF10 q16 total CPU | 410.5 -> 406.0 ms (+1.11%) |
| v41 SF1 q16 node6      | 6.83 -> 6.33 ms (-7.3%)    |
| v41 SF1 q16 total CPU  | 49.7 -> 48.4 ms (+2.62%)   |
| Changed-line coverage  | 21/21 (100.0%)             |

## Decision log

| Observation                                                      | Decision                         |
| ---------------------------------------------------------------- | -------------------------------- |
| Build loop reloads selection/type per row                        | Add no-selection i32 direct loop |
| Other key types or selected builds                               | Keep generic loop unchanged      |
| v41 clean host paired rounds show node and total CPU improvement | Keep specialization              |

## Verification gates

- ssh v41: make test passed (128-core host); local make test and make
  test-filc passed; remote test-filc unavailable because remote filcc lacks
  libyolo libraries/crt objects.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed C line coverage 21/21 (100%) via gcov over test_rel_kernel.

## Boundaries and next

- Fast build path requires direct_mode, !right->selection and I32/DATE key;
  chain order, counts and max_chain identical to generic loop.
- Next: q16 group8 cache layout or q21 filter/group hotspots as separate patches.
