---
id: "0220"
title: "W60: branchless left-only three-column mixed sorted merge compaction"
status: done
priority: P1
area: [lane, join, merge, pipeline, cache]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Extend branchless sorted merge compaction to left-only three-column shapes with two 4-byte left columns and one 8-byte left column, caching right key/row and advancing out_row by the match bit."
compat: "Sorted-order validation, state commits, output rows/values and fallback joins stay exact; other merge shapes keep previous fast paths or generic loop."
---

# W60: branchless left-only three-column mixed sorted merge compaction

## Summary

- q21 node13 sorted merge outputs two 4-byte left values and one 8-byte left
  value, with no right output. The generic merge path ran four copy-list loops
  and reloaded right keys per probe.
- W60 adds lane_host_join_apply_merge_left3_mixed: caches source/output
  pointers and the current right row/key, stores all three left values into
  the current output slot, and advances out_row by the match bit.
- q21 SF1 node13 profile 9.91 -> 8.36 ms (-15.6%); SF2 profile 19.70 ->
  17.88 ms (-9.2%). q21 SF1 no-oracle CPU median +3.05% (min +4.12%);
  SF2 21-round CPU median neutral (-0.59%, min 0.00%).
- Final binary SHA-256:
  e0686fca7351cf352be2dd5f1abc97c8319455543c8bbee16cfa9c7f0dfcd6fd.
- Changed C line coverage 57/57 (100.0%) with gcov over test_rel_kernel;
  added sorted_merge_left3_fixture exact reference check.

## Geometry

```text
+--------------------------+
| sorted probe stream      |
+--------------------------+
             |
             v
+--------------------------+
| cached right key + row   |
+--------------------------+
             |
             v
+--------------------------+
| 2x4B + 1x8B slot store   |
+--------------------------+
```

## Evidence

| Check                   | Result                              |
| ----------------------- | ----------------------------------- |
| q21 SF1 node13 profile  | 9.91 -> 8.36 ms (-15.6%)            |
| q21 SF2 node13 profile  | 19.70 -> 17.88 ms (-9.2%)           |
| q21 SF1 CPU median      | 326.3 -> 316.3 ms (+3.05%)          |
| q21 SF2 CPU median      | 611.2 -> 614.8 ms (-0.59%, neutral) |
| Changed C line coverage | 57/57 (100.0%)                      |

## Decision log

| Observation                                              | Decision                                     |
| -------------------------------------------------------- | -------------------------------------------- |
| q21 node13 left-only 3-column mix is generic merge-bound | Add exact shape fast path                    |
| Right output empty and match ratio ~60%                  | Branchless slot stores + match-bit increment |
| Other merge shapes already have fast paths or generic    | Keep dispatch scoped to L4=2/L8=1/R=0        |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, lint-public,
  git diff --check, code-lint, mr-lint and nmem-lint.
- Changed C line coverage 57/57 (100.0%) measured with gcov.

## Boundaries and next

- Fast path requires non-wide key, left4=2, left8=1, right4=right8=0.
- Next: evaluate join-heavy q2/q11/q22 streaming materialization as a separate patch.
