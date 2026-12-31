---
id: "0230"
title: "W70: compact eight-byte count cache entries with 32-bit tags"
status: done
priority: P1
area: [lane, group, cache, memory]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Shrink two-string count group cache entries from 16 bytes to 8 bytes by using a 32-bit hash tag plus 32-bit group id, halving cache footprint while retaining exact key-copy verification on tag matches."
compat: "Tag match remains only a filter; exact value/length/string comparison against copied keys still runs before cache-hit count increment. Output keys, counts and fallback paths unchanged."
---

# W70: compact eight-byte count cache entries with 32-bit tags

## Summary

- W58 count cache entries were 16 bytes (64-bit tag + group id + reserved);
  SF10 cache is 2MB and random lookups add cache pressure.
- W70 uses an 8-byte entry (32-bit tag + 32-bit group_plus1), halving cache
  footprint to1MB at SF10. Tag match still verifies exact copied key bytes.
- v41 clean host (128-core, taskset -c 10, 11 alternating rounds):
  SF10 q16 node8 62.54 -> 61.87 ms (-1.07%), total CPU 399.6 -> 396.2 ms
  (+0.85%); SF1 node8 5.10 -> 4.82 ms (-5.49%), total CPU 48.7 -> 47.9 ms
  (+1.64%).
- Final binary SHA-256:
  5c19d3a349e8763f474bb96d9008275f4dea9a5dfbf500ff3c1f8df0003b1da6.
- Changed executable C lines covered 3/3 (100%).

## Geometry

```text
+---------------------------+
| hash lookup cache entry   |
+---------------------------+
              |
              v
+---------------------------+
| 8B entry: tag32 + group32 |
+---------------------------+
              |
              v
+---------------------------+
| exact key copy verify     |
+---------------------------+
```

## Evidence

| Check                  | Result                     |
| ---------------------- | -------------------------- |
| v41 SF10 q16 node8     | 62.54 -> 61.87 ms (-1.07%) |
| v41 SF10 q16 total CPU | 399.6 -> 396.2 ms (+0.85%) |
| v41 SF1 q16 node8      | 5.10 -> 4.82 ms (-5.49%)   |
| v41 SF1 q16 total CPU  | 48.7 -> 47.9 ms (+1.64%)   |
| Changed-line coverage  | 3/3 (100.0%)               |

## Decision log

| Observation                        | Decision                                |
| ---------------------------------- | --------------------------------------- |
| 16B cache entries double footprint | Shrink to 8B with 32-bit tag            |
| 32-bit tag may collide             | Keep exact key-copy comparison on match |
| SF1/SF10 both improve on v41       | Accept change                           |

## Verification gates

- Executed ssh v41 make test passed and make test-filc passed with filc-sdk;
  local make test and make test-filc passed.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed C line coverage 3/3 (100%) via gcov.

## Boundaries and next

- Only lane_group_count_cache_entry layout/tag assignment changes; cache
  entries remain calloc/free per fast path call.
- Next: q16 raw scan or q21 hotspots separately.
