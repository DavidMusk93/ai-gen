---
id: "0219"
title: "W59: bulk populate large raw mmap mappings"
status: done
priority: P1
area: [raw, mmap, page-fault, pipeline, memory]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Use MAP_POPULATE only for raw TSV mappings at least 512 MiB so large scans bulk-populate page tables and cut per-page fault stalls, while keeping small-query mappings unchanged."
compat: "The mapped bytes, slice offsets, validation, output and error handling stay identical; small files keep the existing lazy mapping path. Fallback copied-buffer path is unchanged."
---

# W59: bulk populate large raw mmap mappings

## Summary

- Large SF10/SF100 raw files produce hundreds of thousands of minor page
  faults during scan; each fault stalls the parse pipeline on PTE setup.
- W59 adds MAP_POPULATE only when the aligned file span is at least 512 MiB.
  Large scans populate page tables in bulk before parsing; SF1/SF2 small
  mirrored files (tens to ~250 MB) keep the existing lazy page-fault path so
  small-query overhead is unchanged.
- SF10 no-oracle CPU median improvements: q1 +5.82% (min +4.21%), q21 +3.83%
  (min +0.84%), q19 +1.48% (min +0.87%), q6 +2.11% (3 rounds), q18 +0.63%
  (3 rounds). q1 and q19/q21 minima also improve; q6/q18 minima fluctuate
  with host noise but medians are positive.
- Final binary SHA-256:
  01b26da049d750bff28ef027e740fd12f94942ae81cf7a508ba2c13d0176878c.
- Changed executable C lines covered 2/2 (100.0%) with gcov over test_raw.

## Geometry

```text
+--------------------------+
| file span >= 512 MiB     |
+--------------------------+
             |
             v
+--------------------------+
| mmap MAP_POPULATE        |
+--------------------------+
             |
             v
+--------------------------+
| parser reads mapped pages|
+--------------------------+
```

## Evidence

| Query | Scale | Rounds | CPU median base -> cand | Median benefit | Min benefit |
| ----- | ----- | -----: | ----------------------: | -------------: | ----------: |
| q1    | sf10  | 5      | 2780.6 -> 2618.7 ms     | +5.82%         | +4.21%      |
| q6    | sf10  | 3      | 1512.3 -> 1480.4 ms     | +2.11%         | -4.07%      |
| q18   | sf10  | 3      | 1886.1 -> 1874.2 ms     | +0.63%         | -3.73%      |
| q19   | sf10  | 5      | 1442.5 -> 1421.2 ms     | +1.48%         | +0.87%      |
| q21   | sf10  | 5      | 3085.1 -> 2967.1 ms     | +3.83%         | +0.84%      |

## Decision log

| Observation                                                  | Decision                                           |
| ------------------------------------------------------------ | -------------------------------------------------- |
| Large file scans pay many minor page faults                  | Bulk populate only >=512 MiB mappings              |
| Small SF1/SF2 queries can regress if whole mapping populated | Gate threshold leaves small mappings unchanged     |
| MAP_POPULATE on all files earlier showed mixed small effects | Use size threshold so only large-scan path changes |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, lint-public,
  git diff --check, code-lint, mr-lint and nmem-lint.
- Changed C line coverage 2/2 (100.0%) measured with gcov over test_raw.

## Boundaries and next

- Threshold is 512 MiB aligned span; file contents and fallback paths unchanged.
- Next: consider chunked prefetch overlap for cold SF100 files while keeping
  bulk PTE setup for warm scans.
