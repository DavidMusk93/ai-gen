---
id: "0232"
title: "W72: tighten count cache key-copy size and hit guard"
status: done
priority: P1
area: [lane, group, cache, memory]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Shrink count cache key-copy storage from 48 to 36 bytes (q16 key max total 33) and remove redundant group_id < groups guard on cache hit because entries are only populated with live group ids."
compat: "Key copy capacity covers q16 8+25 max key length; longer keys bypass cache copy and use generic slot path; hit still verifies value, lengths and both exact string copies."
---

# W72: tighten count cache key-copy size and hit guard

## Summary

- W70 shrank count cache entries to 8B; W72 shrinks per-group key-copy
  storage from 48 to 36 bytes (q16 brand+type max total 33) and removes the
  redundant group_id < groups guard on cache hit.
- Cache entries are only written for live groups after creation, so a
  non-zero group_plus1 always maps to a valid group id; exact value/length/
  string copy verification remains unchanged.
- v41 clean host (128 cores, taskset -c 10, 11 alternating rounds):
  SF10 q16 node8 60.98 -> 59.88 ms (-1.8%), total CPU 386.2 -> 385.1 ms
  (+0.28%); SF1 node8 4.57 -> 4.46 ms (-2.4%), total CPU 45.9 -> 45.8 ms
  (+0.22%).
- Final binary SHA-256:
  f4af3a288ce35ff04002c5ed500794f58fef027fd1f67cba4df9693335bed488.
- No new executable C lines; existing count-cache reference fixture verifies
  exact hit/miss/new-group behavior.

## Geometry

```text
+---------------------------+
| count cache hit path      |
+---------------------------+
              |
              v
+---------------------------+
| 8B entry + 36B key copy   |
+---------------------------+
              |
              v
+---------------------------+
| exact copy verification   |
+---------------------------+
```

## Evidence

| Check                  | Result                     |
| ---------------------- | -------------------------- |
| v41 SF10 q16 node8     | 60.98 -> 59.88 ms (-1.8%)  |
| v41 SF10 q16 total CPU | 386.2 -> 385.1 ms (+0.28%) |
| v41 SF1 q16 node8      | 4.57 -> 4.46 ms (-2.4%)    |
| v41 SF1 q16 total CPU  | 45.9 -> 45.8 ms (+0.22%)   |
| Exact fixture          | passed                     |

## Decision log

| Observation                                | Decision                                 |
| ------------------------------------------ | ---------------------------------------- |
| q16 key max total 33 bytes; copy stored 48 | Shrink copy bytes to 36                  |
| Cache only populated for live groups       | Remove group_id<groups guard             |
| Longer keys must remain safe               | Existing length checks bypass copy cache |

## Verification gates

- Executed ssh v41 make test passed and make test-filc passed with filc-sdk;
  local make test and make test-filc passed.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Existing count-cache exact fixture passed; changed guards/constant do not
  add executable C lines.

## Boundaries and next

- Key copy capacity drops to 36 bytes; q16 fits, longer keys fall back to
  generic slot probing without cache.
- Next: q16 raw scan or q21 hotspots separately.
