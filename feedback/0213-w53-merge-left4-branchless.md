---
id: "0213"
title: "W53: branchless four-column left-only sorted merge compaction"
status: done
priority: P1
area: [lane, join, merge, pipeline, cache]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Use a dedicated branchless compaction path for sorted merge joins with no right output columns and four int32 left columns, caching the current right key across probes."
compat: "Sorted-order validation, merge state commits, output rows and values, unique-build-key semantics and fallback joins stay exact; unmatched probe writes stay within the output row bound."
---

# W53: branchless four-column left-only sorted merge compaction

## Summary

- Sorted merge joins that output only four int32 left columns and no right
  columns previously ran the generic copy-list merge loop with a per-probe
  match branch and repeated build-selection/right-key loads.
- W53 adds `lane_host_join_apply_merge_left4`: it caches the current right
  key and build row, writes the four left values into the current output slot
  on every probe, and advances `out_row` only by the match bit. Unmatched
  writes land in the current slot within the row bound and are overwritten by
  the next matched row, avoiding a branchy per-row copy path while memory
  traffic stays compacted.
- Sorted violation detection, end-of-call state commits and fallback
  behavior are preserved.
- Paired A/B core 31, 11 alternating rounds, exact oracle every run; receipt
  under docs/receipts/sf1-merge-left4-branchless-2026-12-30/paired-ab.json:
  q21 SF1 execute +3.82% total +2.89%, SF2 execute +4.33% total +0.72%;
  q7 SF1 execute -3.44% total -1.23% (CPU median +3.35%, host/layout noise).
- No-oracle CPU medians: q21 SF1 +3.84% (min +6.7%), SF2 +2.52%, q7 +3.35%.
- All 44 SF1/SF2 raw mirrors exact with final binary
  e39e9960f63e6d4982e38da35ecfbc44d680644242119e426def0e11e50d29ae.
- Changed-line coverage is 58/63 executable changed C lines (92.06%).

## Geometry

```text
+------------------------------------------------------+
| old left-only merge path                             |
| branch on match then copy through generic groups     |
+------------------------------------------------------+
                          |
                          v
+------------------------------------------------------+
| new left-only merge path                             |
| branchless slot store and cached right key state     |
+------------------------------------------------------+
```

## Evidence

| Query | Scale | Implementation   | Paired exec | Total elapsed |
| ----- | ----- | ---------------- | ----------: | ------------: |
| q7    | sf1   | layout guard     | -3.44%      | -1.23%        |
| q21   | sf1   | branchless merge | +3.82%      | +2.89%        |
| q21   | sf2   | branchless merge | +4.33%      | +0.72%        |

- q21 SF1 execute median 308.8 -> 298.2 ms; SF2 656.1 -> 652.6 ms.
- CPU medians confirmed q21 +3.84%/+2.52% and q7 +3.35%; q7 paired swing
  was not confirmed by CPU.
- Added `sorted_merge_left4_fixture` covers all four output columns and 16K
  matched rows.

## Decision log

| Observation                                                 | Decision                                                  |
| ----------------------------------------------------------- | --------------------------------------------------------- |
| Right output groups are empty and left columns are four i32 | Dedicated left4 merge fast path                           |
| Match branch was unpredictable on sparse matched rows       | Store at current slot and advance by match bit            |
| Right key lookup repeated build selection per probe         | Cache build row and key across probes                     |
| Output must stay compacted within row bound                 | Unmatched stores stay in current slot and are overwritten |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, check-public-tree,
  git diff --check.
- 44/44 SF1/SF2 exact oracle with final binary.
- code-lint, mr-lint, nmem-lint pass.
- Changed C line coverage 58/63 (92.06%) measured with gcov over
  test_rel_kernel; uncovered lines are the sorted-order violation return.

## Boundaries and next

- Fast path requires !wide, empty right4/right8 groups, left4 count 4 and
  left8 count 0; all other joins keep the generic merge path.
- Sorted-order violation returns exact state and falls back as before.
- Next: extend branchless compaction to other common merge output shapes.
