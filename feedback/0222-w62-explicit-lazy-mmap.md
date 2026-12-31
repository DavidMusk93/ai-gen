---
id: "0222"
title: "W62: explicit lazy raw mmap with nondumpable mappings"
status: done
priority: P1
area: [raw, mmap, page-fault, perf, resource]
created: 2026-12-31
updated: 2026-12-31
target_gain: "After perf-driven mmap experiments, lock large raw file mappings to explicit lazy zero-copy mmap without no-op MAP_POPULATE|MAP_NONBLOCK flags, and mark mappings MADV_DONTDUMP to avoid multi-GB core dumps."
compat: "Mapping bytes, guard page, slice offsets, fallback copy path and cleanup stay identical; MAP_PRIVATE read-only lazy mapping remains the validated fastest path on the target engine."
---

# W62: explicit lazy raw mmap with nondumpable mappings

## Summary

- Perf-driven validation showed mmap(2) MAP_NONBLOCK causes MAP_POPULATE
  to do nothing since Linux 2.6.23; W61 flags behaved exactly like lazy
  mappings (perf stat minor faults 39,687, same as lazy).
- Direct MAP_POPULATE reduced minor faults to 3,341 and MADV_POPULATE_READ
  to ~3,480, but real raw-parser warm task-clock was not better: RT-pinned
  sf10 q1 median lazy 2668.8 ms vs pop 2794.2 ms vs mincore+madv 2795.2 ms.
- Cold sf10 q1 wall: lazy 12.05/13.35/12.66 s vs pop 14.63/16.34/19.30 s;
  MADV_WILLNEED cold sf1 q1 was 1.62 s vs lazy 0.83 s. Prefetched/copy
  paths lose overlap or add copy CPU.
- Microbench confirmed mmap size affects throughput (warm lazy 16MB 7.1 ms,
  64MB 28.3 ms, 128MB 67.8 ms, 256MB 107.1 ms, 512MB 191.7 ms) and that
  first-touch cold mmap can lose to pread at 128MB (213.3 vs 591.9 ms),
  but the real compute-heavy raw parser favors zero-copy lazy mmap
  (cold sf1 q1 lazy 0.80/1.00/1.25 s vs copy 1.03/1.17/1.50 s).
- W62 makes the policy explicit: plain MAP_PRIVATE|MAP_FIXED lazy mapping,
  POSIX_MADV_SEQUENTIAL, and MADV_DONTDUMP to keep multi-GB raw mappings out
  of crash core dumps.
- Final binary SHA-256:
  3493e87b7c3360c4fdcbdb83035973b9dab5f943a2f86d2008d809321595cd29.
- Changed executable C line madvise(DONTDUMP) covered 63 times (100%).

## Geometry

```text
+---------------------------+
| raw file mapping          |
+---------------------------+
              |
              v
+---------------------------+
| lazy MAP_PRIVATE|MAP_FIXED|
+---------------------------+
              |
              v
+---------------------------+
| MADV_SEQUENTIAL + DONTDUMP|
+---------------------------+
```

## Evidence

| Experiment                      | Result                                            |
| ------------------------------- | ------------------------------------------------- |
| Warm sf10 q1 faults lazy vs pop | 39,687 vs 3,341                                   |
| Warm sf10 q1 RT task-clock      | lazy 2668.8 ms, pop 2794.2 ms                     |
| Cold sf10 q1 wall               | lazy 12.05/13.35/12.66 s, pop 14.63/16.34/19.30 s |
| Mmap lab warm 512MB             | madv_pop 153.9 ms, pop 162.4 ms, lazy 196.9 ms    |
| Mmap lab cold 512MB             | lazy 2542.2 ms, pop 2998.2 ms                     |
| Cold pread copy vs lazy SF1 q1  | 1.03/1.17/1.50 s vs 0.80/1.00/1.25 s              |

## Decision log

| Observation                                                 | Decision               |
| ----------------------------------------------------------- | ---------------------- |
| MAP_POPULATE\|MAP_NONBLOCK defined no-op since Linux 2.6.23 | Remove no-op flags     |
| Prefault cuts faults but not real warm task-clock           | Keep lazy mapping      |
| Cold WILLNEED/prefault/copy slower in engine                | Keep lazy cold overlap |
| Multi-GB mapping can enter core dumps                       | Add MADV_DONTDUMP      |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, lint-public,
  git diff --check, code-lint, mr-lint and nmem-lint.
- Changed executable line coverage 63 hits (100%) with gcov over test_raw.

## Boundaries and next

- Same mapping bytes/slices/fallback behavior; only explicit lazy mapping and
  nondumpable advice change.
- Next: revisit adaptive chunked pread only if cold SF100 IO dominates wall
  separately from CPU pipeline.