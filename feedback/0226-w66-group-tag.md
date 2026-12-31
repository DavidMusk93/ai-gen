---
id: "0226"
title: "W66: byte tag filter for two-string group slot probing"
status: done
priority: P1
area: [lane, group, hash, cache]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Add a per-slot byte tag array to the four-key two-string group hash table so linear-probe collisions with different high hash bits skip reading random output key slices."
compat: "Tags are derived from the same hash; matching group keys always share the tag, so exact equality checks still run on tag matches and output/group order is unchanged."
---

# W66: byte tag filter for two-string group slot probing

## Summary

- q16 group7 is near-unique 4-key grouping: 1.186M rows into 1.186M groups
  with load ~56%; probe collisions read random output slices for exact key
  comparison, causing extra cache misses.
- W66 allocates a byte tag per slot from hash>>32; probe compares slot tag
  before reading out_int/out slices. Tags match only for same hash top byte;
  exact key comparison still guards correctness.
- SF10 q16 node7 profile median 153.36 -> 128.90 ms (-15.95%); total CPU
  median 568.6 -> 526.9 ms (+7.33%), 5 alternating rounds. SF1 neutral
  (small table, little collision pressure).
- Final binary SHA-256:
  7b4eed79ec38a545541e409cd4577103dc44d99aee8f7f70fe3947250f6875e6.
- Changed executable C lines covered 20/20 (100%) by exact group fixtures.

## Geometry

```text
+---------------------------+
| hash and slot probe       |
+---------------------------+
              |
              v
+---------------------------+
| byte tag compare          |
+---------------------------+
              |
              v
+---------------------------+
| exact key compare on hit  |
+---------------------------+
```

## Evidence

| Check                  | Result                        |
| ---------------------- | ----------------------------- |
| SF10 q16 node7 profile | 153.36 -> 128.90 ms (-15.95%) |
| SF10 q16 total CPU     | 568.6 -> 526.9 ms (+7.33%)    |
| SF1 q16 node7 profile  | 8.20 -> 8.28 ms (neutral)     |
| Changed-line coverage  | 20/20 (100.0%)                |

## Decision log

| Observation                                                  | Decision                                       |
| ------------------------------------------------------------ | ---------------------------------------------- |
| Near-unique group collision probes read random output slices | Add byte tag filter                            |
| Same key always yields same hash                             | Safe to skip exact compare when tag differs    |
| SF1 small table collision rare                               | Neutral overhead, keep simple calloc tag array |

## Verification gates

- Executed make test: passed; make test-filc: passed; test_rel_kernel: passed;
  lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Changed C line coverage 20/20 (100%) measured with gcov.

## Boundaries and next

- Exact behavior unchanged; tags only filter probe candidates. Tag array is
  calloc/free per fast-path call.
- Next: q21 filter/group hotspots or join-heavy streaming separately.
