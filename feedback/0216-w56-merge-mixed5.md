---
id: "0216"
title: "W56: branchless five-column mixed sorted merge compaction"
status: done
priority: P1
area: [lane, join, merge, pipeline, cache]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Add a branchless sorted-merge fast path for joins emitting two 4-byte left columns, two 8-byte left columns and one 4-byte right column, caching the current right key and row across probes and advancing the output row by the match bit."
compat: "Sorted-order validation, state commits, output rows and values, unique-build-key semantics and fallback joins stay exact; unmatched slot stores remain within the output row bound and are overwritten by the next matched row."
---

# W56: branchless five-column mixed sorted merge compaction

## Summary

- The generic sorted merge loop copied matched rows through four runtime
  copy-list loops (left4, left8, right4, right8) and reloaded the build row
  and key on every probe.
- W56 adds a dedicated mixed-5 path for the common shape with two 4-byte left
  columns, two 8-byte left columns and one 4-byte right column: direct source
  and output pointers are cached, the current right key and row are reused
  across probes, all five values are stored into the current slot, and
  out_row advances only by the match bit.
- On q7 SF1 the node10 sorted merge profile drops from 50.7 ms to 45.7 ms
  (-9.9%). Controlled no-oracle CPU medians improve 4.13% SF1 and 4.07% SF2
  (minima +2.52% / +0.85%).
- Official paired exact-oracle runs: total elapsed +0.77% SF1 and +4.55% SF2;
  execute paired ratios +0.43% SF1 and +0.01% SF2 under host variance.
- Final binary SHA-256:
  93185f45f0ac35d9646d84b1a8e516e16cbe37a7982a18d32a5cf7083037aa85.
- Changed-line coverage is 65/65 executable changed C lines (100.0%) measured
  with gcov over test_rel_kernel; added sorted_merge_mixed5_fixture checks
  exact rows against the reference and profile merge/fused flags.

## Geometry

```text
old generic sorted merge copy
  probe -> copy_lists thin-type loops -> output slot -> out_row += match
new mixed5 fast path
  probe -> cached right row/key -> direct 2x4B + 2x8B + 1x4B stores
        -> out_row += match (overwrite unmatched slot)
```

## Evidence

| Check                   | Result                              |
| ----------------------- | ----------------------------------- |
| q7 SF1 join10 profile   | 50.7 -> 45.7 ms (-9.9%)             |
| q7 SF1 CPU median       | 263.7 -> 252.8 ms (+4.13%)          |
| q7 SF2 CPU median       | 521.7 -> 500.5 ms (+4.07%)          |
| q7 SF2 CPU minimum      | 476.6 -> 472.6 ms (+0.85%)          |
| q7 paired total elapsed | +0.77% SF1, +4.55% SF2              |
| Changed C line coverage | 65/65 (100.0%) over test_rel_kernel |

- Plan-shape audit across q1..q22: only q7 node10 has the
  L4=2/L8=2/R4=1/R8=0 merge shape; the other merge shapes keep their existing
  paths.
- q7 SF1/SF2 exact oracle verified on every paired run; new fixture checks
  exact reference agreement on 16K mixed-width rows.

## Decision log

| Observation                                                       | Decision                                                                    |
| ----------------------------------------------------------------- | --------------------------------------------------------------------------- |
| Only q7 node10 matches 2x4B + 2x8B + 1x4B left/right output shape | Add narrow mixed5 fast path rather than widening generic loops              |
| Match ratio on q7 is ~100%                                        | Branchless slot stores and match-bit increment beat per-row copy-list loops |
| Mixed4 path earlier hurt sparse q8 merge                          | Do not keep mixed4; keep only the dense mixed5 shape                        |
| Build key is int32                                                | Cache right key/row across probes while rejecting sorted-order regressions  |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, lint-public,
  git diff --check, code-lint, mr-lint and nmem-lint.
- q7 exact oracle SF1/SF2 in paired runs; mixed5 fixture exact vs reference.
- Changed C line coverage 65/65 (100.0%) measured with gcov.

## Boundaries and next

- Fast path requires !wide, left4=2, left8=2, right4=1, right8=0; other
  output shapes keep the generic copy-list merge loop.
- Sorted-order violations and end-of-call state commits return through the
  same fallback contract as left4.
- Next: evaluate branchless merge copy for sparse-match shapes only with an
  explicit work guard, or optimize group sorted key-change branches.
