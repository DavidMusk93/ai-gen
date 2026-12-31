---
id: "0223"
title: "W63: specialized two-column anti/semi host join compaction"
status: done
priority: P1
area: [lane, join, anti, pipeline, cache]
created: 2026-12-31
updated: 2026-12-31
target_gain: "Specialize host semi/anti join compaction for non-wide keys with two 4-byte left output columns and no right outputs, removing runtime output loops and indirect column indexing in dense anti probes."
compat: "Same hash/probe chain traversal, build selection, match semantics and output row ordering; other shapes and filtered/selection inputs keep generic path."
---

# W63: specialized two-column anti/semi host join compaction

## Summary

- q16 node5 is a dense host anti join: 8M probes with only ~4.4K matches,
  emitting two 4-byte left columns for nearly every row through generic
  runtime loops and indirect output arrays.
- W63 adds an exact-shape fast path in lane_host_join_apply_semi for non-wide
  keys, two 4-byte left outputs, no 8-byte/right outputs, no input selection
  and no join filter: direct source/output pointers and a tight probe loop.
- SF10 q16 node5 profile median 66.68 -> 46.86 ms (-29.7%); total CPU median
  607.2 -> 567.6 ms (+6.52%). SF1 node5 5.59 -> 3.85 ms (-31.1%); total CPU
  60.2 -> 56.3 ms (+6.48%), 5 alternating rounds each.
- Final binary SHA-256:
  79bc2eed96ec7ef5e8391387ed5baee799ba8d7765443b9fdc254b03615e9af4.
- Changed executable C lines covered 26/26 (100%) by existing
  q16_chain_host_only_fixture exact reference check.

## Geometry

```text
+---------------------------+
| partsupp probe rows       |
+---------------------------+
              |
              v
+---------------------------+
| small supplier hash chain |
+---------------------------+
              |
              v
+---------------------------+
| direct 2x4B emit on keep  |
+---------------------------+
```

## Evidence

| Check                  | Result                     |
| ---------------------- | -------------------------- |
| SF10 q16 node5 profile | 66.68 -> 46.86 ms (-29.7%) |
| SF10 q16 total CPU     | 607.2 -> 567.6 ms (+6.52%) |
| SF1 q16 node5 profile  | 5.59 -> 3.85 ms (-31.1%)   |
| SF1 q16 total CPU      | 60.2 -> 56.3 ms (+6.48%)   |
| Changed-line coverage  | 26/26 (100.0%)             |

## Decision log

| Observation                                 | Decision                             |
| ------------------------------------------- | ------------------------------------ |
| Dense anti emits almost every probe row     | Add direct-pointer two-column path   |
| Generic runtime output loops dominate node5 | Specialize exact non-wide 2x4B shape |
| Filtered/selection/shape variants           | Keep generic path unchanged          |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, lint-public,
  git diff --check, code-lint, mr-lint and nmem-lint.
- Changed C line coverage 26/26 (100%) measured with gcov.

## Boundaries and next

- Fast path requires non-wide key, left4.count=2, left8=0, right4=right8=0,
  out_count=2, no join_filter and no in_sel; build_sel supported.
- Next: inspect q21 filter/group hotspots or join-heavy streaming separately.
